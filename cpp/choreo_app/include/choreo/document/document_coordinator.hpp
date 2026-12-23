// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "choreo/document/document_persistence.hpp"
#include "choreo/document/document_store.hpp"

namespace choreo::document::application {

class SerializedExecutor {
 public:
  using Task = std::function<void()>;

  virtual ~SerializedExecutor() = default;

  // Post is thread-safe, queues tasks without running them inline, and executes
  // them serially in submission order. The host must report task exceptions.
  // The executor must outlive coordinators.
  virtual void Post(Task task) = 0;
  virtual bool IsCurrent() const noexcept = 0;
};

enum class CoordinatorErrorCode {
  stale_revision,
  stale_project,
  coordinator_stopped,
  project_closed,
  project_already_open,
  subscription_not_found,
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
  PersistenceDirtyState dirty;
};

struct DocumentEvent {
  std::uint64_t sequence = 0;
  std::shared_ptr<const Document> snapshot;
  std::uint64_t revision = 0;
  ProjectToken projectToken;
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

  DocumentCoordinator(DocumentContent initialDocument,
                      SerializedExecutor& executor,
                      std::size_t historyLimit = 100);
  ~DocumentCoordinator();

  DocumentCoordinator(const DocumentCoordinator&) = delete;
  DocumentCoordinator& operator=(const DocumentCoordinator&) = delete;
  DocumentCoordinator(DocumentCoordinator&&) = delete;
  DocumentCoordinator& operator=(DocumentCoordinator&&) = delete;

  OperationResult<DocumentView> GetView() const;
  OperationResult<DocumentView> Commit(DocumentContent document,
                                       std::uint64_t expectedRevision);
  OperationResult<DocumentView> CommitGeneratedTrajectory(
      Trajectory trajectory, ProjectToken expectedProjectToken);
  OperationResult<DocumentView> Undo();
  OperationResult<DocumentView> Redo();

  // The caller supplies parsed content and the matching serialized baseline.
  OperationResult<DocumentView> OpenProject(
      DocumentContent document, persistence::SerializedDocument savedFiles,
      ProjectToken expectedProjectToken);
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
  ServiceStatusSubscription SubscribeStatus(StatusListener listener);
  OperationResult<std::monostate> UnsubscribeStatus(std::uint64_t id);
  OperationResult<std::monostate> Shutdown();

 private:
  struct State;
  void RequireOwnerContext() const;
  void QueueStatusEvent(ServiceStatusEvent event);
  OperationResult<DocumentView> LoadProject(
      DocumentContent document, persistence::SerializedDocument savedFiles,
      ProjectToken expectedProjectToken, bool opening);

  std::shared_ptr<State> state_;
};

}  // namespace choreo::document::application
