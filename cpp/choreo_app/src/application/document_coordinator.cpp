// Copyright (c) Choreo contributors

#include "choreo/document/document_coordinator.hpp"

#include <atomic>
#include <map>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace choreo::document::application {
namespace {

template <typename StateType>
DocumentView MakeView(const StateType& state) {
  const auto snapshot = state.session.Snapshot();
  DocumentView view;
  view.snapshot = snapshot;
  view.revision = state.session.Revision();
  view.projectEpoch = state.projectEpoch;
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

}  // namespace

struct DocumentCoordinator::State {
  struct ListenerRegistration {
    Listener listener;
    std::uint64_t initialRevision;
  };

  State(DocumentContent initialDocument, SerializedExecutor& executor,
        std::size_t historyLimit)
      : executor{executor}, session{std::move(initialDocument), historyLimit} {}

  SerializedExecutor& executor;
  session::DocumentStore session;
  persistence::DocumentPersistence persistence;
  std::atomic_bool accepting{true};
  bool shutdownComplete = false;
  std::uint64_t projectEpoch = 1;
  std::uint64_t nextListenerId = 0;
  std::uint64_t eventSequence = 0;
  session::DocumentStore::ListenerId storeListenerId = 0;
  std::map<std::uint64_t, ListenerRegistration> listeners;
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

        state->executor.Post([weakState, snapshot = std::move(snapshot),
                              revision]() mutable {
          const auto state = weakState.lock();
          if (!state || !state->accepting.load()) {
            return;
          }
          const DocumentEvent event{++state->eventSequence, std::move(snapshot),
                                    revision, state->projectEpoch};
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
  return MakeView(*state_);
}

OperationResult<DocumentView> DocumentCoordinator::Commit(
    DocumentContent document, std::uint64_t expectedRevision) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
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
    Trajectory trajectory) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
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
  try {
    state_->session.Redo();
    return MakeView(*state_);
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

DocumentSubscription DocumentCoordinator::Subscribe(Listener listener) {
  RequireOwnerContext();
  if (!state_->accepting.load()) {
    throw std::logic_error("document coordinator is stopped");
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

OperationResult<std::monostate> DocumentCoordinator::Shutdown() {
  RequireOwnerContext();
  if (!state_->shutdownComplete) {
    state_->accepting.store(false);
    ++state_->projectEpoch;
    state_->session.Unsubscribe(state_->storeListenerId);
    state_->listeners.clear();
    state_->shutdownComplete = true;
  }
  return std::monostate{};
}

}  // namespace choreo::document::application
