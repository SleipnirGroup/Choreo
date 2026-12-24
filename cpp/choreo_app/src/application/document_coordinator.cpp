// Copyright (c) Choreo contributors

#include "choreo/document/document_coordinator.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../session/detail/generated_trajectory_validation.hpp"

namespace choreo::document::application {
namespace {

constexpr std::size_t kMaxRetainedCompletedStatuses = 100;

class WorkspaceChangeGuard {
 public:
  explicit WorkspaceChangeGuard(bool& active) : active_{active} {
    if (active_) {
      throw std::logic_error("workspace change is already being applied");
    }
    active_ = true;
  }
  ~WorkspaceChangeGuard() { active_ = false; }

 private:
  bool& active_;
};

template <typename StateType>
DocumentView MakeView(const StateType& state) {
  const auto snapshot = state.session.Snapshot();
  DocumentView view;
  view.snapshot = snapshot;
  view.revision = state.session.Revision();
  view.projectToken = state.projectToken;
  view.canEdit =
      !state.filesystemQueue || !state.filesystemQueue->FreezesChanges();
  view.canChangeTrajectorySet =
      !state.filesystemQueue ||
      !state.filesystemQueue->PreservesTrajectorySet();
  view.canUndo = view.canChangeTrajectorySet && state.session.CanUndo();
  view.canRedo = view.canChangeTrajectorySet && state.session.CanRedo();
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

template <typename T>
bool SameOptionalJson(const std::optional<T>& left,
                      const std::optional<T>& right) {
  if (!left || !right) {
    return left.has_value() == right.has_value();
  }
  return wpi::util::json{*left} == wpi::util::json{*right};
}

void RequireUnchangedGeneratedData(const Document& current,
                                   const DocumentContent& proposed) {
  for (const auto& [id, trajectory] : proposed.trajectories) {
    const auto* previous = current.trajectories.find(id);
    if (previous == &trajectory) {
      continue;
    }
    if (!previous) {
      if (trajectory.config || trajectory.snapshot || trajectory.output) {
        throw std::invalid_argument(
            "new trajectories cannot contain generated data");
      }
    } else if (!SameOptionalJson(previous->config, trajectory.config) ||
               !SameOptionalJson(previous->snapshot, trajectory.snapshot) ||
               !SameOptionalJson(previous->output, trajectory.output)) {
      throw std::invalid_argument(
          "generated data must be submitted as a generation result");
    }
  }
}

bool SameTrajectoryIds(const Document& current,
                       const DocumentContent& proposed) {
  if (current.trajectories.size() != proposed.trajectories.size()) {
    return false;
  }
  for (const auto& [id, trajectory] : current.trajectories) {
    if (!proposed.trajectories.find(id)) {
      return false;
    }
  }
  return true;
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

  State(DocumentContent initialDocument, SequentialExecutor& executor,
        std::size_t historyLimit)
      : executor{executor}, session{std::move(initialDocument), historyLimit} {}

  SequentialExecutor& executor;
  session::DocumentStore session;
  persistence::DocumentPersistence persistence;
  std::atomic_bool accepting{true};
  bool acceptingChanges = true;
  filesystem::FilesystemQueue* filesystemQueue = nullptr;
  bool applyingWorkspaceChange = false;
  bool shutdownComplete = false;
  bool projectOpen = true;
  ProjectToken projectToken{1};
  std::uint64_t nextListenerId = 0;
  std::uint64_t nextStatusListenerId = 0;
  std::uint64_t nextProjectFilesListenerId = 0;
  std::uint64_t projectFilesSequence = 0;
  std::uint64_t eventSequence = 0;
  std::uint64_t statusSequence = 0;
  session::DocumentStore::ListenerId storeListenerId = 0;
  std::map<std::uint64_t, ListenerRegistration> listeners;
  std::map<std::uint64_t, StatusListenerRegistration> statusListeners;
  std::map<std::uint64_t, ProjectFilesListener> projectFilesListeners;
  std::optional<persistence::DocumentFiles> projectFiles;
  std::vector<StatusEntry> statuses;
  std::map<std::string, std::deque<Trajectory>> pendingGenerated;
};

DocumentCoordinator::DocumentCoordinator(DocumentContent initialDocument,
                                         SequentialExecutor& executor,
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

void DocumentCoordinator::RequireExecutorContext() const {
  if (!state_->executor.IsCurrent()) {
    throw std::logic_error(
        "document coordinator must be used on its sequential executor");
  }
}

OperationResult<DocumentView> DocumentCoordinator::GetView() const {
  RequireExecutorContext();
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

OperationResult<ProjectToken> DocumentCoordinator::GetProjectToken() const {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  return state_->projectToken;
}

OperationResult<DocumentView> DocumentCoordinator::Commit(
    DocumentContent document, std::uint64_t expectedRevision) {
  RequireExecutorContext();
  if (!state_->accepting.load() || !state_->acceptingChanges) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  if (state_->filesystemQueue && state_->filesystemQueue->FreezesChanges() &&
      !state_->applyingWorkspaceChange) {
    return CoordinatorError{CoordinatorErrorCode::file_work_in_progress,
                            "document changes must wait for file work"};
  }
  try {
    if (state_->session.Revision() != expectedRevision) {
      return CoordinatorError{CoordinatorErrorCode::stale_revision,
                              "document revision is stale"};
    }
    if (state_->filesystemQueue &&
        state_->filesystemQueue->PreservesTrajectorySet() &&
        !state_->applyingWorkspaceChange &&
        !SameTrajectoryIds(*state_->session.Snapshot(), document)) {
      return CoordinatorError{
          CoordinatorErrorCode::file_work_in_progress,
          "trajectory additions and removals must wait for file work"};
    }
    if (state_->projectFiles && !state_->applyingWorkspaceChange &&
        !SameTrajectoryIds(*state_->session.Snapshot(), document)) {
      return CoordinatorError{CoordinatorErrorCode::operation_failed,
                              "use the workspace to change trajectory files"};
    }
    RequireUnchangedGeneratedData(*state_->session.Snapshot(), document);
    state_->session.Commit(std::move(document), expectedRevision);
    ProcessPendingGeneratedTrajectories(state_);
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

OperationResult<GeneratedTrajectorySubmission>
DocumentCoordinator::CommitGeneratedTrajectory(
    Trajectory trajectory, ProjectToken expectedProjectToken) {
  RequireExecutorContext();
  if (!state_->accepting.load() || !state_->acceptingChanges) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  if (state_->filesystemQueue && state_->filesystemQueue->FreezesChanges()) {
    return CoordinatorError{CoordinatorErrorCode::file_work_in_progress,
                            "generation must wait for history file work"};
  }
  if (expectedProjectToken != state_->projectToken) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "project changed before generation completed"};
  }
  try {
    static_cast<void>(session::detail::ValidateGeneratedTrajectory(
        *state_->session.Snapshot(), trajectory));
    const auto view = MakeView(*state_);
    const auto id = trajectory.uuid;
    const auto dirty = view.dirty.trajectories.find(trajectory.uuid);
    if ((state_->projectFiles &&
         ((state_->filesystemQueue && state_->filesystemQueue->Busy()) ||
          view.dirty.project || view.dirty.variables ||
          (dirty != view.dirty.trajectories.end() && dirty->second))) ||
        state_->pendingGenerated.count(id) != 0) {
      auto& pending = state_->pendingGenerated[id];
      pending.push_back(std::move(trajectory));
      const auto status = PublishStatus(
          {ServiceKind::generation, "pending:" + id, ServiceStatusState::queued,
           std::nullopt, "waiting for input saves"},
          expectedProjectToken);
      if (const auto* error = std::get_if<CoordinatorError>(&status)) {
        pending.pop_back();
        if (pending.empty()) {
          state_->pendingGenerated.erase(id);
        }
        return *error;
      }
      return GeneratedTrajectorySubmission{view, true};
    }
    state_->session.CommitGeneratedTrajectory(std::move(trajectory));
    return GeneratedTrajectorySubmission{MakeView(*state_), false};
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

OperationResult<DocumentView> DocumentCoordinator::Undo() {
  RequireExecutorContext();
  if (!state_->accepting.load() || !state_->acceptingChanges) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  if (state_->filesystemQueue &&
      state_->filesystemQueue->PreservesTrajectorySet() &&
      !state_->applyingWorkspaceChange) {
    return CoordinatorError{CoordinatorErrorCode::file_work_in_progress,
                            "undo must wait for file work"};
  }
  try {
    const auto target = state_->session.UndoSnapshot();
    if (target && state_->projectFiles && !state_->applyingWorkspaceChange &&
        !SameTrajectoryIds(*state_->session.Snapshot(),
                           static_cast<DocumentContent>(*target))) {
      return CoordinatorError{CoordinatorErrorCode::operation_failed,
                              "use workspace undo for trajectory changes"};
    }
    state_->session.Undo();
    ProcessPendingGeneratedTrajectories(state_);
    return MakeView(*state_);
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

OperationResult<DocumentView> DocumentCoordinator::Redo() {
  RequireExecutorContext();
  if (!state_->accepting.load() || !state_->acceptingChanges) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  if (state_->filesystemQueue &&
      state_->filesystemQueue->PreservesTrajectorySet() &&
      !state_->applyingWorkspaceChange) {
    return CoordinatorError{CoordinatorErrorCode::file_work_in_progress,
                            "redo must wait for file work"};
  }
  try {
    const auto target = state_->session.RedoSnapshot();
    if (target && state_->projectFiles && !state_->applyingWorkspaceChange &&
        !SameTrajectoryIds(*state_->session.Snapshot(),
                           static_cast<DocumentContent>(*target))) {
      return CoordinatorError{CoordinatorErrorCode::operation_failed,
                              "use workspace redo for trajectory changes"};
    }
    state_->session.Redo();
    ProcessPendingGeneratedTrajectories(state_);
    return MakeView(*state_);
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

OperationResult<std::shared_ptr<const Document>>
DocumentCoordinator::PreviewHistory(bool redo) {
  RequireExecutorContext();
  if (!state_->accepting.load() || !state_->acceptingChanges) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  try {
    return redo ? state_->session.RedoSnapshot()
                : state_->session.UndoSnapshot();
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

OperationResult<std::monostate>
DocumentCoordinator::ValidateWorkspaceCompletion(
    const DocumentContent& document, const persistence::DocumentFiles& files,
    std::uint64_t expectedRevision, ProjectToken expectedProjectToken) {
  RequireExecutorContext();
  if (!state_->accepting.load() || !state_->acceptingChanges) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen || !state_->projectFiles) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no disk-backed project is open"};
  }
  if (expectedProjectToken != state_->projectToken) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "workspace change belongs to a stale project"};
  }
  if (expectedRevision != state_->session.Revision()) {
    return CoordinatorError{CoordinatorErrorCode::stale_revision,
                            "document changed during workspace work"};
  }
  if (!state_->filesystemQueue ||
      !state_->filesystemQueue->InOperationCallback() ||
      (state_->filesystemQueue->CurrentPurpose() !=
           filesystem::OperationPurpose::trajectory_change &&
       state_->filesystemQueue->CurrentPurpose() !=
           filesystem::OperationPurpose::history_transition)) {
    return CoordinatorError{
        CoordinatorErrorCode::file_work_in_progress,
        "workspace completion requires its queued filesystem operation"};
  }
  if (!persistence::CompatibleDocumentFiles(*state_->projectFiles, files) ||
      document.trajectories.size() != files.trajectories.size()) {
    return CoordinatorError{CoordinatorErrorCode::operation_failed,
                            "workspace bindings do not match the document"};
  }
  for (const auto& [id, trajectory] : document.trajectories) {
    if (!files.trajectories.contains(id)) {
      return CoordinatorError{CoordinatorErrorCode::operation_failed,
                              "workspace bindings omit a trajectory"};
    }
  }
  return std::monostate{};
}

OperationResult<DocumentView> DocumentCoordinator::CompleteWorkspaceEdit(
    DocumentContent document, persistence::DocumentFiles files,
    std::uint64_t expectedRevision, ProjectToken expectedProjectToken) {
  auto valid = ValidateWorkspaceCompletion(document, files, expectedRevision,
                                           expectedProjectToken);
  if (const auto* error = std::get_if<CoordinatorError>(&valid)) {
    return *error;
  }
  WorkspaceChangeGuard guard{state_->applyingWorkspaceChange};
  auto committed = [&] {
    try {
      return Commit(std::move(document), expectedRevision);
    } catch (...) {
      if (state_->session.Revision() != expectedRevision) {
        ApplyWorkspaceBindings(files);
      }
      throw;
    }
  }();
  if (state_->session.Revision() != expectedRevision) {
    ApplyWorkspaceBindings(files);
    QueueProjectFilesEvent({state_->projectToken, state_->projectFiles});
  }
  if (std::holds_alternative<DocumentView>(committed)) {
    committed = MakeView(*state_);
  }
  return committed;
}

OperationResult<DocumentView> DocumentCoordinator::CompleteWorkspaceHistory(
    bool redo, persistence::DocumentFiles files, std::uint64_t expectedRevision,
    ProjectToken expectedProjectToken) {
  const auto preview = PreviewHistory(redo);
  if (const auto* error = std::get_if<CoordinatorError>(&preview)) {
    return *error;
  }
  const auto& target = std::get<std::shared_ptr<const Document>>(preview);
  if (!target) {
    return CoordinatorError{CoordinatorErrorCode::operation_failed,
                            "no history entry is available"};
  }
  const auto valid =
      ValidateWorkspaceCompletion(static_cast<DocumentContent>(*target), files,
                                  expectedRevision, expectedProjectToken);
  if (const auto* error = std::get_if<CoordinatorError>(&valid)) {
    return *error;
  }
  WorkspaceChangeGuard guard{state_->applyingWorkspaceChange};
  auto applied = [&] {
    try {
      return redo ? Redo() : Undo();
    } catch (...) {
      if (state_->session.Revision() != expectedRevision) {
        ApplyWorkspaceBindings(files);
      }
      throw;
    }
  }();
  if (state_->session.Revision() != expectedRevision) {
    ApplyWorkspaceBindings(files);
    QueueProjectFilesEvent({state_->projectToken, state_->projectFiles});
  }
  if (std::holds_alternative<DocumentView>(applied)) {
    applied = MakeView(*state_);
  }
  return applied;
}

void DocumentCoordinator::ApplyWorkspaceBindings(
    persistence::DocumentFiles& files) noexcept {
  static_assert(
      noexcept(state_->projectFiles->trajectories.swap(files.trajectories)));
  for (const auto& [id, path] : state_->projectFiles->trajectories) {
    if (!files.trajectories.contains(id)) {
      state_->persistence.ForgetSavedTrajectory(id);
    }
  }
  state_->projectFiles->trajectories.swap(files.trajectories);
  ++state_->projectFilesSequence;
}

std::uint64_t DocumentCoordinator::WorkspaceRevision() const {
  RequireExecutorContext();
  return state_->session.Revision();
}

OperationResult<DocumentView> DocumentCoordinator::RecordSavedFiles(
    persistence::SerializedDocument serialized,
    const persistence::SaveSet& saveSet, const persistence::SaveResult& result,
    ProjectToken expectedProjectToken) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (expectedProjectToken != state_->projectToken) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "save belongs to a stale project"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  try {
    state_->persistence.MarkSaved(std::move(serialized), saveSet, result);
    ProcessPendingGeneratedTrajectories(state_);
    return MakeView(*state_);
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

void DocumentCoordinator::ProcessPendingGeneratedTrajectories(
    const std::shared_ptr<State>& state) {
  if (!state->projectOpen ||
      (state->filesystemQueue && state->filesystemQueue->Busy())) {
    return;
  }
  for (auto it = state->pendingGenerated.begin();
       it != state->pendingGenerated.end();) {
    const auto id = it->first;
    auto& pending = it->second;
    while (!pending.empty()) {
      const auto view = MakeView(*state);
      const auto dirty = view.dirty.trajectories.find(id);
      if (view.dirty.project || view.dirty.variables ||
          (dirty != view.dirty.trajectories.end() && dirty->second)) {
        break;
      }
      auto trajectory = std::move(pending.front());
      pending.pop_front();
      try {
        state->session.CommitGeneratedTrajectory(std::move(trajectory));
        static_cast<void>(PublishStatusForState(
            state, {ServiceKind::generation, "pending:" + id,
                    pending.empty() ? ServiceStatusState::succeeded
                                    : ServiceStatusState::queued,
                    std::nullopt,
                    pending.empty() ? "input saves completed"
                                    : "waiting for input saves"}));
      } catch (const std::exception& error) {
        static_cast<void>(PublishStatusForState(
            state, {ServiceKind::generation, "pending:" + id,
                    ServiceStatusState::failed, std::nullopt, error.what()}));
      }
    }
    if (pending.empty()) {
      it = state->pendingGenerated.erase(it);
    } else {
      ++it;
    }
  }
}

void DocumentCoordinator::AttachFilesystemQueue(
    filesystem::FilesystemQueue& queue) {
  RequireExecutorContext();
  if (!state_->accepting.load() ||
      (state_->filesystemQueue && state_->filesystemQueue != &queue)) {
    throw std::logic_error("coordinator requires one active filesystem queue");
  }
  if (state_->filesystemQueue) {
    return;
  }
  std::weak_ptr<State> weakState = state_;
  queue.SetFinishedCallback([weakState] {
    if (const auto state = weakState.lock(); state && state->accepting.load()) {
      ProcessPendingGeneratedTrajectories(state);
    }
  });
  state_->filesystemQueue = &queue;
}

OperationResult<std::monostate> DocumentCoordinator::QuiesceChanges() {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  state_->acceptingChanges = false;
  return std::monostate{};
}

OperationResult<std::monostate> DocumentCoordinator::SetProjectFiles(
    persistence::DocumentFiles files, ProjectToken expectedProjectToken) {
  RequireExecutorContext();
  if (!state_->accepting.load() || !state_->acceptingChanges) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  if (state_->projectToken != expectedProjectToken) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "file bindings belong to a stale project"};
  }
  if (state_->filesystemQueue && state_->filesystemQueue->Busy() &&
      !state_->filesystemQueue->InOperationCallback() &&
      !state_->applyingWorkspaceChange) {
    return CoordinatorError{
        CoordinatorErrorCode::file_work_in_progress,
        "file bindings cannot change during filesystem work"};
  }
  if (state_->projectFiles &&
      !persistence::CompatibleDocumentFiles(*state_->projectFiles, files)) {
    return CoordinatorError{CoordinatorErrorCode::operation_failed,
                            "existing file paths require a project reload"};
  }
  if (state_->projectFiles) {
    for (const auto& [id, path] : state_->projectFiles->trajectories) {
      if (!files.trajectories.contains(id)) {
        state_->persistence.ForgetSavedTrajectory(id);
      }
    }
  }
  state_->projectFiles = std::move(files);
  ++state_->projectFilesSequence;
  QueueProjectFilesEvent({state_->projectToken, state_->projectFiles});
  return std::monostate{};
}

OperationResult<std::optional<persistence::DocumentFiles>>
DocumentCoordinator::GetProjectFiles() const {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  return state_->projectFiles;
}

std::uint64_t DocumentCoordinator::SubscribeProjectFiles(
    ProjectFilesListener listener) {
  RequireExecutorContext();
  if (!state_->accepting.load() || !listener) {
    throw std::invalid_argument("file bindings require an active coordinator");
  }
  const auto id = state_->nextProjectFilesListenerId++;
  state_->projectFilesListeners.emplace(id, std::move(listener));
  if (state_->projectFiles) {
    QueueProjectFilesEvent({state_->projectToken, state_->projectFiles}, id);
  }
  return id;
}

OperationResult<std::monostate> DocumentCoordinator::UnsubscribeProjectFiles(
    std::uint64_t id) {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (state_->projectFilesListeners.erase(id) == 0) {
    return CoordinatorError{CoordinatorErrorCode::subscription_not_found,
                            "file-binding subscription was not found"};
  }
  return std::monostate{};
}

void DocumentCoordinator::QueueProjectFilesEvent(
    ProjectFilesEvent event, std::optional<std::uint64_t> recipient) {
  std::weak_ptr<State> weakState = state_;
  const auto sequence = state_->projectFilesSequence;
  std::vector<std::uint64_t> recipients;
  for (const auto& [id, listener] : state_->projectFilesListeners) {
    if (!recipient || *recipient == id) {
      recipients.push_back(id);
    }
  }
  state_->executor.Post([weakState, event = std::move(event), sequence,
                         recipients = std::move(recipients)] {
    const auto state = weakState.lock();
    if (!state || !state->accepting.load() ||
        state->projectToken != event.projectToken ||
        state->projectFilesSequence != sequence) {
      return;
    }
    std::vector<ProjectFilesListener> listeners;
    for (const auto id : recipients) {
      const auto listener = state->projectFilesListeners.find(id);
      if (listener != state->projectFilesListeners.end()) {
        listeners.push_back(listener->second);
      }
    }
    for (const auto& listener : listeners) {
      listener(event);
    }
  });
}

OperationResult<DocumentView> DocumentCoordinator::OpenProject(
    DocumentContent document, persistence::SerializedDocument savedFiles,
    ProjectToken expectedProjectToken) {
  return LoadProject(std::move(document), std::move(savedFiles),
                     expectedProjectToken, true);
}

OperationResult<DocumentView> DocumentCoordinator::OpenInMemoryProject(
    DocumentContent document, ProjectToken expectedProjectToken) {
  return LoadProject(std::move(document), std::nullopt, expectedProjectToken,
                     true);
}

OperationResult<DocumentView> DocumentCoordinator::ReplaceProject(
    DocumentContent document, persistence::SerializedDocument savedFiles,
    ProjectToken expectedProjectToken) {
  return LoadProject(std::move(document), std::move(savedFiles),
                     expectedProjectToken, false);
}

OperationResult<ProjectToken> DocumentCoordinator::CloseProject(
    ProjectToken expectedProjectToken) {
  RequireExecutorContext();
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
    DocumentContent document,
    std::optional<persistence::SerializedDocument> savedFiles,
    ProjectToken expectedProjectToken, bool opening) {
  RequireExecutorContext();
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

    if (savedFiles) {
      state_->persistence.ResetSaved(*savedFiles);
    } else {
      state_->persistence.ClearSaved();
    }
    state_->session.Reload(std::move(prepared));
    state_->projectOpen = true;
    return MakeView(*state_);
  } catch (const std::exception& error) {
    return ToOperationError(error);
  }
}

OperationResult<ProjectToken> DocumentCoordinator::AdvanceProjectEpoch(
    ProjectToken expectedProjectToken) {
  RequireExecutorContext();
  if (!state_->accepting.load() || !state_->acceptingChanges) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (expectedProjectToken != state_->projectToken) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "project changed before its lifetime advanced"};
  }
  if (state_->filesystemQueue && state_->filesystemQueue->Busy() &&
      !state_->filesystemQueue->InOperationCallback()) {
    return CoordinatorError{
        CoordinatorErrorCode::file_work_in_progress,
        "filesystem work must finish before switching projects"};
  }
  if (state_->projectToken.value_ ==
      std::numeric_limits<std::uint64_t>::max()) {
    return CoordinatorError{CoordinatorErrorCode::operation_failed,
                            "project token space is exhausted"};
  }

  ++state_->projectToken.value_;
  state_->pendingGenerated.clear();
  state_->projectFiles.reset();
  ++state_->projectFilesSequence;
  QueueProjectFilesEvent({state_->projectToken, std::nullopt});
  state_->statuses.clear();
  QueueStatusEvent(state_, ServiceStatusEvent{
                               ++state_->statusSequence, state_->projectToken,
                               ServiceStatusEvent::Kind::reset, std::nullopt});
  return state_->projectToken;
}

OperationResult<std::monostate> DocumentCoordinator::PublishStatus(
    ServiceStatus status, ProjectToken expectedProjectToken) {
  RequireExecutorContext();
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
  return PublishStatusForState(state_, std::move(status));
}

OperationResult<std::monostate> DocumentCoordinator::PublishStatusForState(
    const std::shared_ptr<State>& state, ServiceStatus status) {
  if (status.operationId.empty() ||
      (status.progress && (!std::isfinite(*status.progress) ||
                           *status.progress < 0.0 || *status.progress > 1.0))) {
    return CoordinatorError{CoordinatorErrorCode::invalid_status,
                            "status requires an operation ID and progress "
                            "between zero and one"};
  }

  const auto existing =
      std::find_if(state->statuses.begin(), state->statuses.end(),
                   [&status](const State::StatusEntry& item) {
                     return item.status.service == status.service &&
                            item.status.operationId == status.operationId;
                   });
  const auto sequence = ++state->statusSequence;
  if (existing == state->statuses.end()) {
    state->statuses.push_back({status, sequence});
  } else {
    *existing = {status, sequence};
  }

  auto terminalCount = static_cast<std::size_t>(
      std::count_if(state->statuses.begin(), state->statuses.end(),
                    [](const State::StatusEntry& entry) {
                      return IsTerminal(entry.status.state);
                    }));
  while (terminalCount > kMaxRetainedCompletedStatuses) {
    auto oldestTerminal = state->statuses.end();
    for (auto iter = state->statuses.begin(); iter != state->statuses.end();
         ++iter) {
      if (IsTerminal(iter->status.state) &&
          (oldestTerminal == state->statuses.end() ||
           iter->sequence < oldestTerminal->sequence)) {
        oldestTerminal = iter;
      }
    }
    state->statuses.erase(oldestTerminal);
    --terminalCount;
  }

  QueueStatusEvent(state, ServiceStatusEvent{sequence, state->projectToken,
                                             ServiceStatusEvent::Kind::updated,
                                             std::move(status)});
  return std::monostate{};
}

void DocumentCoordinator::QueueStatusEvent(const std::shared_ptr<State>& state,
                                           ServiceStatusEvent event) {
  std::weak_ptr<State> weakState = state;
  state->executor.Post([weakState, event = std::move(event)] {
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
  RequireExecutorContext();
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
  RequireExecutorContext();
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
  RequireExecutorContext();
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
  RequireExecutorContext();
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
  RequireExecutorContext();
  if (state_->filesystemQueue && state_->filesystemQueue->Busy()) {
    return CoordinatorError{CoordinatorErrorCode::file_work_in_progress,
                            "filesystem work must finish before shutdown"};
  }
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
    state_->projectFilesListeners.clear();
    state_->projectFiles.reset();
    state_->shutdownComplete = true;
  }
  return std::monostate{};
}

}  // namespace choreo::document::application
