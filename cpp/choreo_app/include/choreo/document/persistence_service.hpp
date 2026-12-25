// Copyright (c) Choreo contributors

#pragma once

#include <functional>
#include <memory>
#include <set>
#include <string>

#include <coro/task.hpp>

#include "choreo/document/document_coordinator.hpp"
#include "choreo/document/document_persistence.hpp"
#include "choreo/document/filesystem_queue.hpp"

namespace choreo::document::persistence {

// Methods run on the coordinator's sequential executor. The executor and
// filesystem queue must outlive the service and its accepted save completions.
class PersistenceService {
 public:
  PersistenceService(application::DocumentCoordinator& coordinator,
                     application::SequentialExecutor& executor,
                     filesystem::FilesystemQueue& filesystemQueue);
  ~PersistenceService();
  PersistenceService(const PersistenceService&) = delete;
  PersistenceService& operator=(const PersistenceService&) = delete;

  // Use the coordinator's authoritative file paths and schedule the current
  // snapshot. New trajectory IDs are saved using exclusive creation.
  application::OperationResult<std::monostate> UseProjectFiles(
      DocumentFiles files, application::ProjectToken token,
      std::set<std::string> newTrajectories = {});
  // Schedule another attempt, including files that failed for this snapshot.
  application::OperationResult<std::monostate> Retry();
  // Stop accepting new saves while allowing an in-flight completion to apply.
  void Quiesce();
  // After quiescing, retry and drain the latest snapshot with file paths.
  // Return an error if any files remain dirty or trajectory creates/deletes
  // remain pending. A project without file paths needs no flush. The service
  // and executor must outlive the returned task.
  coro::task<application::OperationResult<std::monostate>> FlushAsync();
  // Unsubscribe and stop the service; reject shutdown while a save or flush
  // is outstanding.
  application::OperationResult<std::monostate> Shutdown();

 private:
  void BeginFlush(
      std::function<void(application::OperationResult<std::monostate>)>
          completion);
  struct State;
  std::shared_ptr<State> state_;
};

}  // namespace choreo::document::persistence
