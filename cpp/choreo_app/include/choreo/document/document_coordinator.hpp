// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <variant>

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
  coordinator_stopped,
  subscription_not_found,
  operation_failed
};

struct CoordinatorError {
  CoordinatorErrorCode code;
  std::string message;
};

template <typename T>
using OperationResult = std::variant<T, CoordinatorError>;

struct PersistenceDirtyState {
  bool project = false;
  bool variables = false;
  std::map<std::string, bool> trajectories;
};

struct DocumentView {
  std::shared_ptr<const Document> snapshot;
  std::uint64_t revision = 0;
  std::uint64_t projectEpoch = 0;
  bool canUndo = false;
  bool canRedo = false;
  PersistenceDirtyState dirty;
};

struct DocumentEvent {
  std::uint64_t sequence = 0;
  std::shared_ptr<const Document> snapshot;
  std::uint64_t revision = 0;
  std::uint64_t projectEpoch = 0;
};

struct DocumentSubscription {
  std::uint64_t id = 0;
  DocumentView initialView;
};

class DocumentCoordinator {
 public:
  using Listener = std::function<void(const DocumentEvent&)>;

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
      Trajectory trajectory);
  OperationResult<DocumentView> Undo();
  OperationResult<DocumentView> Redo();

  DocumentSubscription Subscribe(Listener listener);
  OperationResult<std::monostate> Unsubscribe(std::uint64_t id);
  OperationResult<std::monostate> Shutdown();

 private:
  struct State;
  void RequireOwnerContext() const;

  std::shared_ptr<State> state_;
};

}  // namespace choreo::document::application
