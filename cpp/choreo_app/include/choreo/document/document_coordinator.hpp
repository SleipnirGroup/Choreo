// Copyright (c) Choreo contributors

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "choreo/document/document_persistence.hpp"
#include "choreo/document/document_store.hpp"
#include "choreo/document/filesystem_queue.hpp"
#include "choreo/document/sequential_executor.hpp"

namespace choreo::document::workspace {
class WorkspaceService;
}

namespace choreo::document::application {

enum class CoordinatorErrorCode {
  stale_revision,
  stale_project,
  coordinator_stopped,
  project_closed,
  project_already_open,
  subscription_not_found,
  file_work_in_progress,
  invalid_status,
  operation_failed
};

struct CoordinatorError {
  CoordinatorErrorCode code;
  std::string message;
};

template <typename T>
using OperationResult = std::variant<T, CoordinatorError>;

// Opaque identifier for one project lifetime; use the token from DocumentView.
class ProjectToken {
 public:
  ProjectToken() = default;

  friend bool operator==(const ProjectToken&, const ProjectToken&) = default;

 private:
  explicit ProjectToken(std::uint64_t value) : value_{value} {}

  std::uint64_t value_ = 0;

  friend class DocumentCoordinator;
};

enum class ServiceKind { persistence, generation, codegen, workspace };

enum class ServiceStatusState { queued, running, succeeded, failed, cancelled };

struct ServiceStatus {
  ServiceKind service;
  std::string operationId;
  ServiceStatusState state;
  std::optional<double> progress;
  std::string message;
};

struct PersistenceDirtyState {
  bool project = false;
  bool variables = false;
  std::map<std::string, bool> trajectories;
};

struct DocumentView {
  std::shared_ptr<const Document> snapshot;
  std::uint64_t revision = 0;
  ProjectToken projectToken;
  bool canUndo = false;
  bool canRedo = false;
  bool canChangeTrajectorySet = true;
  bool canEdit = true;
  PersistenceDirtyState dirty;
};

struct DocumentEvent {
  std::uint64_t sequence = 0;
  std::shared_ptr<const Document> snapshot;
  std::uint64_t revision = 0;
  ProjectToken projectToken;
};

struct ProjectFilesEvent {
  ProjectToken projectToken;
  std::optional<persistence::DocumentFiles> files;
};

// Physical trajectory creations and deletions still to be completed.
struct PendingTrajectoryFiles {
  std::map<std::string, std::filesystem::path> create;
  std::map<std::string, std::filesystem::path> remove;
};

struct DocumentSubscription {
  std::uint64_t id = 0;
  DocumentView initialView;
};

struct ServiceStatusEvent {
  enum class Kind { updated, reset };

  std::uint64_t sequence = 0;
  ProjectToken projectToken;
  Kind kind = Kind::updated;
  std::optional<ServiceStatus> status;
};

struct ServiceStatusSnapshot {
  std::uint64_t sequence = 0;
  ProjectToken projectToken;
  std::vector<ServiceStatus> statuses;
};

struct ServiceStatusSubscription {
  std::uint64_t id = 0;
  ServiceStatusSnapshot initialStatus;
};

class DocumentCoordinator {
 public:
  using Listener = std::function<void(const DocumentEvent&)>;
  using StatusListener = std::function<void(const ServiceStatusEvent&)>;
  using ProjectFilesListener = std::function<void(const ProjectFilesEvent&)>;

  DocumentCoordinator(DocumentContent initialDocument,
                      SequentialExecutor& executor,
                      std::size_t historyLimit = 100);
  ~DocumentCoordinator();

  DocumentCoordinator(const DocumentCoordinator&) = delete;
  DocumentCoordinator& operator=(const DocumentCoordinator&) = delete;
  DocumentCoordinator(DocumentCoordinator&&) = delete;
  DocumentCoordinator& operator=(DocumentCoordinator&&) = delete;

  OperationResult<DocumentView> GetView() const;
  OperationResult<ProjectToken> GetProjectToken() const;
  OperationResult<DocumentView> Commit(DocumentContent document,
                                       std::uint64_t expectedRevision);
  OperationResult<DocumentView> CommitGeneratedTrajectory(
      Trajectory trajectory, ProjectToken expectedProjectToken);
  OperationResult<DocumentView> Undo();
  OperationResult<DocumentView> Redo();

  // Apply outcomes in physical write order. The serialized content must be
  // the exact content written, not the current snapshot.
  OperationResult<DocumentView> RecordSavedFiles(
      persistence::SerializedDocument serialized,
      const persistence::SaveSet& saveSet,
      const persistence::SaveResult& result, ProjectToken expectedProjectToken);

  // The queue and executor must outlive the coordinator and attached services.
  void AttachFilesystemQueue(filesystem::FilesystemQueue& queue);
  // Reject new edits and project changes while allowing pending saves to
  // finish.
  OperationResult<std::monostate> QuiesceChanges();
  // Set compatible file paths for the current project and notify listeners.
  // Removed trajectory paths lose their saved baselines.
  OperationResult<std::monostate> SetProjectFiles(
      persistence::DocumentFiles files, ProjectToken expectedProjectToken);
  // Return the current file paths, or an empty optional for an in-memory
  // project.
  OperationResult<std::optional<persistence::DocumentFiles>> GetProjectFiles()
      const;
  // Return outstanding trajectory creates and deletes for the project token.
  OperationResult<PendingTrajectoryFiles> GetPendingTrajectoryFiles(
      ProjectToken expectedProjectToken) const;
  // Clear completed ID/path pairs that still match pending work. This must run
  // in an active filesystem operation callback.
  OperationResult<std::monostate> CompleteTrajectoryFiles(
      const PendingTrajectoryFiles& completed,
      ProjectToken expectedProjectToken);
  // Subscribe to deferred file-path changes, including the current paths when
  // they exist; unsubscribe removes the listener by ID.
  std::uint64_t SubscribeProjectFiles(ProjectFilesListener listener);
  OperationResult<std::monostate> UnsubscribeProjectFiles(std::uint64_t id);

  // The caller supplies parsed content and the matching serialized baseline.
  OperationResult<DocumentView> OpenProject(
      DocumentContent document, persistence::SerializedDocument savedFiles,
      ProjectToken expectedProjectToken);
  // Open a new project with no saved files or filesystem paths.
  OperationResult<DocumentView> OpenInMemoryProject(
      DocumentContent document, ProjectToken expectedProjectToken);
  OperationResult<DocumentView> ReplaceProject(
      DocumentContent document, persistence::SerializedDocument savedFiles,
      ProjectToken expectedProjectToken);
  OperationResult<ProjectToken> CloseProject(ProjectToken expectedProjectToken);

  // Invalidates work captured for the current project lifetime. Lifecycle
  // methods use this when opening, replacing, and closing a project.
  OperationResult<ProjectToken> AdvanceProjectEpoch(
      ProjectToken expectedProjectToken);
  // Status changes are independent of document revisions and require the
  // project token captured when the operation began.
  OperationResult<std::monostate> PublishStatus(
      ServiceStatus status, ProjectToken expectedProjectToken);

  DocumentSubscription Subscribe(Listener listener);
  OperationResult<std::monostate> Unsubscribe(std::uint64_t id);
  ServiceStatusSnapshot GetStatusSnapshot() const;
  ServiceStatusSubscription SubscribeStatus(StatusListener listener);
  OperationResult<std::monostate> UnsubscribeStatus(std::uint64_t id);
  OperationResult<std::monostate> Shutdown();

 private:
  friend class workspace::WorkspaceService;
  struct State;
  OperationResult<std::shared_ptr<const Document>> PreviewHistory(bool redo);
  // Commit an edit with matching file paths and record resulting file changes.
  OperationResult<DocumentView> CompleteWorkspaceEdit(
      DocumentContent document, persistence::DocumentFiles files,
      std::uint64_t expectedRevision, ProjectToken expectedProjectToken);
  // Apply undo/redo with matching file paths and record resulting file changes.
  OperationResult<DocumentView> CompleteWorkspaceHistory(
      bool redo, persistence::DocumentFiles files,
      std::uint64_t expectedRevision, ProjectToken expectedProjectToken);
  std::uint64_t WorkspaceRevision() const;
  void RequireExecutorContext() const;
  static void QueueStatusEvent(const std::shared_ptr<State>& state,
                               ServiceStatusEvent event);
  static SequentialExecutor::Task MakeStatusEventTask(
      const std::shared_ptr<State>& state, ServiceStatusEvent event);
  static OperationResult<std::monostate> PublishStatusForState(
      const std::shared_ptr<State>& state, ServiceStatus status);
  void QueueProjectFilesEvent(
      ProjectFilesEvent event,
      std::optional<std::uint64_t> recipient = std::nullopt);
  SequentialExecutor::Task MakeProjectFilesEventTask(
      ProjectFilesEvent event, std::uint64_t sequence,
      std::optional<std::uint64_t> recipient = std::nullopt);
  OperationResult<DocumentView> LoadProject(
      DocumentContent document,
      std::optional<persistence::SerializedDocument> savedFiles,
      ProjectToken expectedProjectToken, bool opening);
  OperationResult<std::monostate> ValidateWorkspaceCompletion(
      const DocumentContent& document, const persistence::DocumentFiles& files,
      std::uint64_t expectedRevision, ProjectToken expectedProjectToken);
  PendingTrajectoryFiles PrepareTrajectoryFiles(
      const persistence::DocumentFiles& files) const;
  void ApplyWorkspaceFilePaths(persistence::DocumentFiles& files,
                               PendingTrajectoryFiles& pending) noexcept;

  std::shared_ptr<State> state_;
};

}  // namespace choreo::document::application
