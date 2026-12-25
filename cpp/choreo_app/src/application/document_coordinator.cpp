// Copyright (c) Choreo contributors

#include "choreo/document/document_coordinator.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace choreo::document::application {
namespace {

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
  view.dirty.project = state.persistence.IsProjectDirty(snapshot) ||
                       !state.pendingTrajectoryFiles.remove.empty();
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
  std::map<std::uint64_t, StatusListener> statusListeners;
  std::map<std::uint64_t, ProjectFilesListener> projectFilesListeners;
  std::optional<persistence::DocumentFiles> projectFiles;
  PendingTrajectoryFiles pendingTrajectoryFiles;
  std::vector<ServiceStatus> statuses;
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
    state_->session.CommitGeneratedTrajectory(std::move(trajectory));
    return MakeView(*state_);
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
                            "workspace file paths do not match the document"};
  }
  for (const auto& [id, trajectory] : document.trajectories) {
    if (!files.trajectories.contains(id)) {
      return CoordinatorError{CoordinatorErrorCode::operation_failed,
                              "workspace file paths omit a trajectory"};
    }
  }
  return std::monostate{};
}

// Commit a workspace edit and install its file mappings and pending changes
// whenever the document revision advances, including notification failures.
OperationResult<DocumentView> DocumentCoordinator::CompleteWorkspaceEdit(
    DocumentContent document, persistence::DocumentFiles files,
    std::uint64_t expectedRevision, ProjectToken expectedProjectToken) {
  auto valid = ValidateWorkspaceCompletion(document, files, expectedRevision,
                                           expectedProjectToken);
  if (const auto* error = std::get_if<CoordinatorError>(&valid)) {
    return *error;
  }
  auto pending = PrepareTrajectoryFiles(files);
  auto delivery = state_->executor.Reserve(MakeProjectFilesEventTask(
      {state_->projectToken, files}, state_->projectFilesSequence + 1));
  WorkspaceChangeGuard guard{state_->applyingWorkspaceChange};
  auto committed = [&] {
    try {
      return Commit(std::move(document), expectedRevision);
    } catch (...) {
      if (state_->session.Revision() != expectedRevision) {
        ApplyWorkspaceFilePaths(files, pending);
        state_->executor.PostReserved(std::move(delivery));
      }
      throw;
    }
  }();
  if (state_->session.Revision() != expectedRevision) {
    ApplyWorkspaceFilePaths(files, pending);
    state_->executor.PostReserved(std::move(delivery));
  }
  if (std::holds_alternative<DocumentView>(committed)) {
    committed = MakeView(*state_);
  }
  return committed;
}

// Apply a previewed history change and install its file mappings and pending
// changes whenever the document revision advances.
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
  auto pending = PrepareTrajectoryFiles(files);
  auto delivery = state_->executor.Reserve(MakeProjectFilesEventTask(
      {state_->projectToken, files}, state_->projectFilesSequence + 1));
  WorkspaceChangeGuard guard{state_->applyingWorkspaceChange};
  auto applied = [&] {
    try {
      return redo ? Redo() : Undo();
    } catch (...) {
      if (state_->session.Revision() != expectedRevision) {
        ApplyWorkspaceFilePaths(files, pending);
        state_->executor.PostReserved(std::move(delivery));
      }
      throw;
    }
  }();
  if (state_->session.Revision() != expectedRevision) {
    ApplyWorkspaceFilePaths(files, pending);
    state_->executor.PostReserved(std::move(delivery));
  }
  if (std::holds_alternative<DocumentView>(applied)) {
    applied = MakeView(*state_);
  }
  return applied;
}

// Reconcile the current and target mappings with pending work. Removing a
// pending create cancels it; restoring a pending deletion at the same path
// cancels the deletion.
PendingTrajectoryFiles DocumentCoordinator::PrepareTrajectoryFiles(
    const persistence::DocumentFiles& files) const {
  auto pending = state_->pendingTrajectoryFiles;
  for (const auto& [id, path] : state_->projectFiles->trajectories) {
    if (!files.trajectories.contains(id) && pending.create.erase(id) == 0) {
      pending.remove.insert_or_assign(id, path);
    }
  }
  for (const auto& [id, path] : files.trajectories) {
    if (state_->projectFiles->trajectories.contains(id)) {
      continue;
    }
    const auto removed = pending.remove.find(id);
    if (removed != pending.remove.end() && removed->second == path) {
      pending.remove.erase(removed);
    } else {
      pending.create.insert_or_assign(id, path);
    }
  }
  return pending;
}

// Install trajectory paths and pending changes after a workspace commit,
// forgetting saved baselines for trajectories no longer present.
void DocumentCoordinator::ApplyWorkspaceFilePaths(
    persistence::DocumentFiles& files,
    PendingTrajectoryFiles& pending) noexcept {
  static_assert(
      noexcept(state_->projectFiles->trajectories.swap(files.trajectories)));
  for (const auto& [id, path] : state_->projectFiles->trajectories) {
    if (!files.trajectories.contains(id)) {
      state_->persistence.ForgetSavedTrajectory(id);
    }
  }
  state_->projectFiles->trajectories.swap(files.trajectories);
  state_->pendingTrajectoryFiles.create.swap(pending.create);
  state_->pendingTrajectoryFiles.remove.swap(pending.remove);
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
    return MakeView(*state_);
  } catch (const std::exception& error) {
    return ToOperationError(error);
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
                            "file paths belong to a stale project"};
  }
  if (state_->filesystemQueue && state_->filesystemQueue->Busy() &&
      !state_->filesystemQueue->InOperationCallback() &&
      !state_->applyingWorkspaceChange) {
    return CoordinatorError{CoordinatorErrorCode::file_work_in_progress,
                            "file paths cannot change during filesystem work"};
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

OperationResult<PendingTrajectoryFiles>
DocumentCoordinator::GetPendingTrajectoryFiles(
    ProjectToken expectedProjectToken) const {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    return CoordinatorError{CoordinatorErrorCode::coordinator_stopped,
                            "document coordinator is stopped"};
  }
  if (!state_->projectOpen) {
    return CoordinatorError{CoordinatorErrorCode::project_closed,
                            "no project is open"};
  }
  if (state_->projectToken != expectedProjectToken) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "trajectory work belongs to a stale project"};
  }
  return state_->pendingTrajectoryFiles;
}

OperationResult<std::monostate> DocumentCoordinator::CompleteTrajectoryFiles(
    const PendingTrajectoryFiles& completed,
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
  if (state_->projectToken != expectedProjectToken) {
    return CoordinatorError{CoordinatorErrorCode::stale_project,
                            "trajectory work belongs to a stale project"};
  }
  if (!state_->filesystemQueue ||
      !state_->filesystemQueue->InOperationCallback()) {
    return CoordinatorError{CoordinatorErrorCode::file_work_in_progress,
                            "trajectory completion requires filesystem work"};
  }
  const auto clear = [](auto& current, const auto& done) {
    for (const auto& [id, path] : done) {
      const auto it = current.find(id);
      if (it != current.end() && it->second == path) {
        current.erase(it);
      }
    }
  };
  clear(state_->pendingTrajectoryFiles.create, completed.create);
  clear(state_->pendingTrajectoryFiles.remove, completed.remove);
  return std::monostate{};
}

std::uint64_t DocumentCoordinator::SubscribeProjectFiles(
    ProjectFilesListener listener) {
  RequireExecutorContext();
  if (!state_->accepting.load() || !listener) {
    throw std::invalid_argument("file paths require an active coordinator");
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
                            "file-path subscription was not found"};
  }
  return std::monostate{};
}

void DocumentCoordinator::QueueProjectFilesEvent(
    ProjectFilesEvent event, std::optional<std::uint64_t> recipient) {
  state_->executor.Post(MakeProjectFilesEventTask(
      std::move(event), state_->projectFilesSequence, recipient));
}

SequentialExecutor::Task DocumentCoordinator::MakeProjectFilesEventTask(
    ProjectFilesEvent event, std::uint64_t sequence,
    std::optional<std::uint64_t> recipient) {
  std::weak_ptr<State> weakState = state_;
  std::vector<std::uint64_t> recipients;
  for (const auto& [id, listener] : state_->projectFilesListeners) {
    if (!recipient || *recipient == id) {
      recipients.push_back(id);
    }
  }
  return [weakState, event = std::move(event), sequence,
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
  };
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
  state_->pendingTrajectoryFiles = {};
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

  const auto sequence = state->statusSequence + 1;
  ServiceStatus entry = status;
  auto delivery = state->executor.Reserve(MakeStatusEventTask(
      state, ServiceStatusEvent{sequence, state->projectToken,
                                ServiceStatusEvent::Kind::updated,
                                std::move(status)}));
  const auto existing =
      std::find_if(state->statuses.begin(), state->statuses.end(),
                   [&entry](const ServiceStatus& item) {
                     return item.service == entry.service &&
                            item.operationId == entry.operationId;
                   });
  if (existing == state->statuses.end()) {
    state->statuses.push_back(std::move(entry));
  } else {
    *existing = std::move(entry);
  }
  state->statusSequence = sequence;

  state->executor.PostReserved(std::move(delivery));
  return std::monostate{};
}

void DocumentCoordinator::QueueStatusEvent(const std::shared_ptr<State>& state,
                                           ServiceStatusEvent event) {
  state->executor.Post(MakeStatusEventTask(state, std::move(event)));
}

SequentialExecutor::Task DocumentCoordinator::MakeStatusEventTask(
    const std::shared_ptr<State>& state, ServiceStatusEvent event) {
  std::weak_ptr<State> weakState = state;
  return [weakState, event = std::move(event)] {
    const auto state = weakState.lock();
    if (!state || !state->accepting.load()) {
      return;
    }

    std::vector<StatusListener> listeners;
    listeners.reserve(state->statusListeners.size());
    for (const auto& [id, listener] : state->statusListeners) {
      listeners.push_back(listener);
    }
    for (const auto& listener : listeners) {
      listener(event);
    }
  };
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

ServiceStatusSnapshot DocumentCoordinator::GetStatusSnapshot() const {
  RequireExecutorContext();
  if (!state_->accepting.load()) {
    throw std::logic_error("document coordinator is stopped");
  }
  return {state_->statusSequence, state_->projectToken, state_->statuses};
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
  auto initialStatus = GetStatusSnapshot();
  state_->statusListeners.emplace(id, std::move(listener));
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
