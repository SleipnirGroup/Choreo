// Copyright (c) Choreo contributors

#include "choreo/document/document_coordinator.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace choreo::document::application {
namespace {

constexpr std::size_t kMaxRetainedCompletedStatuses = 100;

template <typename StateType>
DocumentView MakeView(const StateType& state) {
  const auto snapshot = state.session.Snapshot();
  DocumentView view;
  view.snapshot = snapshot;
  view.revision = state.session.Revision();
  view.projectToken = state.projectToken;
  view.canUndo = state.session.CanUndo();
  view.canRedo = state.session.CanRedo();
  view.dirty.project = state.persistence.IsProjectDirty(snapshot);
  view.dirty.variables = state.persistence.IsVariablesDirty(snapshot);
  for (const auto& trajectory : snapshot->trajectories) {
    const auto& id = trajectory.first;
    view.dirty.trajectories.emplace(
        id, state.persistence.IsTrajectoryFileDirty(snapshot, id));
  }
  return view;
}

CoordinatorError ToOperationError(const std::exception& error) {
  return {CoordinatorErrorCode::operation_failed, error.what()};
}

bool IsTerminal(ServiceStatusState state) {
  return state == ServiceStatusState::succeeded ||
         state == ServiceStatusState::failed ||
         state == ServiceStatusState::cancelled;
}

}  // namespace

struct DocumentCoordinator::State {
  struct ListenerRegistration {
    Listener listener;
    std::uint64_t initialRevision;
  };
  struct StatusListenerRegistration {
    StatusListener listener;
    std::uint64_t initialSequence;
  };
  struct StatusEntry {
    ServiceStatus status;
    std::uint64_t sequence;
  };

  State(DocumentContent initialDocument, SerializedExecutor& executor,
        std::size_t historyLimit)
      : executor{executor}, session{std::move(initialDocument), historyLimit} {}

  SerializedExecutor& executor;
  session::DocumentStore session;
  persistence::DocumentPersistence persistence;
  std::atomic_bool accepting{true};
  bool shutdownComplete = false;
  bool projectOpen = true;
  ProjectToken projectToken{1};
  std::uint64_t nextListenerId = 0;
  std::uint64_t nextStatusListenerId = 0;
  std::uint64_t eventSequence = 0;
  std::uint64_t statusSequence = 0;
  session::DocumentStore::ListenerId storeListenerId = 0;
  std::map<std::uint64_t, ListenerRegistration> listeners;
  std::map<std::uint64_t, StatusListenerRegistration> statusListeners;
  std::vector<StatusEntry> statuses;
};

DocumentCoordinator::DocumentCoordinator(DocumentContent initialDocument,
                                         SerializedExecutor& executor,
                                         std::size_t historyLimit)
    : state_{std::make_shared<State>(std::move(initialDocument), executor,
                                     historyLimit)} {
  std::weak_ptr<State> weakState = state_;
  state_->storeListenerId = state_->session.Subscribe(
      [weakState](std::shared_ptr<const Document> snapshot,
                  std::uint64_t revision) {
        const auto state = weakState.lock();
        if (!state || !state->accepting.load()) {
          return;
        }
        const auto projectToken = state->projectToken;

        state->executor.Post([weakState, snapshot = std::move(snapshot),
                              revision, projectToken]() mutable {
          const auto state = weakState.lock();
          if (!state || !state->accepting.load() ||
              projectToken != state->projectToken) {
            return;
          }
          const DocumentEvent event{++state->eventSequence, std::move(snapshot),
                                    revision, projectToken};
          std::vector<Listener> listeners;
          listeners.reserve(state->listeners.size());
          for (const auto& [id, registration] : state->listeners) {
            if (event.revision > registration.initialRevision) {
              listeners.push_back(registration.listener);
            }
          }
          for (const auto& listener : listeners) {
            listener(event);
          }
        });
      });
}

DocumentCoordinator::~DocumentCoordinator() {
  state_->accepting.store(false);
}

void DocumentCoordinator::RequireOwnerContext() const {
  if (!state_->executor.IsCurrent()) {
    throw std::logic_error(
        "document coordinator must be used on its serialized executor");
  }
}

OperationResult<DocumentView> DocumentCoordinator::GetView() const {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  return MakeView(*state_);
}

OperationResult<DocumentView> DocumentCoordinator::Commit(
    DocumentContent document, std::uint64_t expectedRevision) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  try {
    state_->session.Commit(std::move(document), expectedRevision);
    return MakeView(*state_);
  } catch (const std::invalid_argument& error) {
    if (state_->session.Revision() != expectedRevision) {
      return CoordinatorError{CoordinatorErrorCode::stale_revision,
                              error.what()};
    }
    return ToOperationError(error);
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

OperationResult<DocumentView> DocumentCoordinator::CommitGeneratedTrajectory(
    Trajectory trajectory, ProjectToken expectedProjectToken) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  if (expectedProjectToken != state_->projectToken) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "project changed before generation completed"};
  }
  try {
    state_->session.CommitGeneratedTrajectory(std::move(trajectory));
    return MakeView(*state_);
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

OperationResult<DocumentView> DocumentCoordinator::Undo() {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  try {
    state_->session.Undo();
    return MakeView(*state_);
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

OperationResult<DocumentView> DocumentCoordinator::Redo() {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  try {
    state_->session.Redo();
    return MakeView(*state_);
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

OperationResult<DocumentView> DocumentCoordinator::OpenProject(
    DocumentContent document, persistence::SerializedDocument savedFiles,
    ProjectToken expectedProjectToken) {
  return LoadProject(std::move(document), std::move(savedFiles),
                     expectedProjectToken, true);
}

OperationResult<DocumentView> DocumentCoordinator::ReplaceProject(
    DocumentContent document, persistence::SerializedDocument savedFiles,
    ProjectToken expectedProjectToken) {
  return LoadProject(std::move(document), std::move(savedFiles),
                     expectedProjectToken, false);
}

OperationResult<ProjectToken> DocumentCoordinator::CloseProject(
    ProjectToken expectedProjectToken) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }

  auto advanced = AdvanceProjectEpoch(expectedProjectToken);
  if (const auto* error = std::get_if<CoordinatorError>(&advanced)) {
    return *error;
  }
  state_->projectOpen = false;
  return std::get<ProjectToken>(advanced);
}

OperationResult<DocumentView> DocumentCoordinator::LoadProject(
    DocumentContent document, persistence::SerializedDocument savedFiles,
    ProjectToken expectedProjectToken, bool opening) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (expectedProjectToken != state_->projectToken) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "project changed before it could be loaded"};
  }
  if (opening && state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_already_open,
                            "a project is already open"};
  }
  if (!opening && !state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open to replace"};
  }

  try {
    auto prepared = state_->session.PrepareReload(document);
    auto advanced = AdvanceProjectEpoch(expectedProjectToken);
    if (const auto* error = std::get_if<CoordinatorError>(&advanced)) {
      return *error;
    }

    state_->persistence.ResetSaved(savedFiles);
    state_->session.Reload(std::move(prepared));
    state_->projectOpen = true;
    return MakeView(*state_);
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

OperationResult<ProjectToken> DocumentCoordinator::AdvanceProjectEpoch(
    ProjectToken expectedProjectToken) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (expectedProjectToken != state_->projectToken) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "project changed before its lifetime advanced"};
  }
  if (state_->projectToken.value_ ==
      std::numeric_limits<std::uint64_t>::max()) {
    return CoordinatorError{CoordinatorErrorCode::operation_failed,
                            "project token space is exhausted"};
  }

  ++state_->projectToken.value_;
  state_->statuses.clear();
  QueueStatusEvent(
      ServiceStatusEvent{++state_->statusSequence, state_->projectToken,
                         ServiceStatusEvent::Kind::reset, std::nullopt});
  return state_->projectToken;
}

OperationResult<std::monostate> DocumentCoordinator::PublishStatus(
    ServiceStatus status, ProjectToken expectedProjectToken) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (expectedProjectToken != state_->projectToken) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "status belongs to a stale project"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  if (status.operationId.empty() ||
      (status.progress && (!std::isfinite(*status.progress) ||
                           *status.progress < 0.0 || *status.progress > 1.0))) {
    return CoordinatorError{CoordinatorErrorCode::invalid_status,
                            "status requires an operation ID and progress "
                            "between zero and one"};
  }

  const auto existing =
      std::find_if(state_->statuses.begin(), state_->statuses.end(),
                   [&status](const State::StatusEntry& item) {
                     return item.status.service == status.service &&
                            item.status.operationId == status.operationId;
                   });
  const auto sequence = ++state_->statusSequence;
  if (existing == state_->statuses.end()) {
    state_->statuses.push_back({status, sequence});
  } else {
    *existing = {status, sequence};
  }

  auto terminalCount = static_cast<std::size_t>(
      std::count_if(state_->statuses.begin(), state_->statuses.end(),
                    [](const State::StatusEntry& entry) {
                      return IsTerminal(entry.status.state);
                    }));
  while (terminalCount > kMaxRetainedCompletedStatuses) {
    auto oldestTerminal = state_->statuses.end();
    for (auto iter = state_->statuses.begin(); iter != state_->statuses.end();
         ++iter) {
      if (IsTerminal(iter->status.state) &&
          (oldestTerminal == state_->statuses.end() ||
           iter->sequence < oldestTerminal->sequence)) {
        oldestTerminal = iter;
      }
    }
    state_->statuses.erase(oldestTerminal);
    --terminalCount;
  }

  QueueStatusEvent(ServiceStatusEvent{sequence, state_->projectToken,
                                      ServiceStatusEvent::Kind::updated,
                                      std::move(status)});
  return std::monostate{};
}

void DocumentCoordinator::QueueStatusEvent(ServiceStatusEvent event) {
  std::weak_ptr<State> weakState = state_;
  state_->executor.Post([weakState, event = std::move(event)] {
    const auto state = weakState.lock();
    if (!state || !state->accepting.load()) {
      return;
    }

    std::vector<StatusListener> listeners;
    listeners.reserve(state->statusListeners.size());
    for (const auto& [id, registration] : state->statusListeners) {
      if (event.sequence > registration.initialSequence) {
        listeners.push_back(registration.listener);
      }
    }
    for (const auto& listener : listeners) {
      listener(event);
    }
  });
}

DocumentSubscription DocumentCoordinator::Subscribe(Listener listener) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    throw std::logic_error("document coordinator is stopped");
  }
  if (!state_->projectOpen) {
    throw std::logic_error("no project is open");
  }
  if (!listener) {
    throw std::invalid_argument("listener cannot be empty");
  }

  const auto id = state_->nextListenerId++;
  auto initialView = MakeView(*state_);
  state_->listeners.emplace(id, State::ListenerRegistration{
                                    std::move(listener), initialView.revision});
  return {id, std::move(initialView)};
}

OperationResult<std::monostate> DocumentCoordinator::Unsubscribe(
    std::uint64_t id) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (state_->listeners.erase(id) == 0) {
    return CoordinatorError{CoordinatorErrorCode::subscription_not_found,
                            "document subscription was not found"};
  }
  return std::monostate{};
}

ServiceStatusSubscription DocumentCoordinator::SubscribeStatus(
    StatusListener listener) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    throw std::logic_error("document coordinator is stopped");
  }
  if (!listener) {
    throw std::invalid_argument("status listener cannot be empty");
  }

  const auto id = state_->nextStatusListenerId++;
  std::vector<ServiceStatus> statuses;
  statuses.reserve(state_->statuses.size());
  for (const auto& entry : state_->statuses) {
    statuses.push_back(entry.status);
  }
  ServiceStatusSnapshot initialStatus{
      state_->statusSequence, state_->projectToken, std::move(statuses)};
  state_->statusListeners.emplace(
      id, State::StatusListenerRegistration{std::move(listener),
                                            initialStatus.sequence});
  return {id, std::move(initialStatus)};
}

OperationResult<std::monostate> DocumentCoordinator::UnsubscribeStatus(
    std::uint64_t id) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (state_->statusListeners.erase(id) == 0) {
    return CoordinatorError{CoordinatorErrorCode::subscription_not_found,
                            "status subscription was not found"};
  }
  return std::monostate{};
}

OperationResult<std::monostate> DocumentCoordinator::Shutdown() {
  RequireOwnerContext();
  if (!state_->shutdownComplete) {
    state_->accepting.store(false);
    state_->projectOpen = false;
    if (state_->projectToken.value_ !=
        std::numeric_limits<std::uint64_t>::max()) {
      ++state_->projectToken.value_;
    }
    state_->statuses.clear();
    state_->session.Unsubscribe(state_->storeListenerId);
    state_->listeners.clear();
    state_->statusListeners.clear();
    state_->shutdownComplete = true;
  }
  return std::monostate{};
}

}  // namespace choreo::document::application
