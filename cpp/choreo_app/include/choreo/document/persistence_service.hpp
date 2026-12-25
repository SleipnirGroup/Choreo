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

  // The files must already match the coordinator's authoritative binding.
  application::OperationResult<std::monostate> Bind(
      DocumentFiles files, application::ProjectToken token,
      std::set<std::string> newTrajectories = {});
  application::OperationResult<std::monostate> Retry();
  // Stop accepting new saves while allowing an in-flight completion to apply.
  void Quiesce();
  // After quiescing, save the latest bound snapshot and report completion.
  // The service and executor must outlive the returned task.
  coro::task<application::OperationResult<std::monostate>> FlushAsync();
  application::OperationResult<std::monostate> Shutdown();

 private:
  void BeginFlush(
      std::function<void(application::OperationResult<std::monostate>)>
          completion);
  struct State;
  std::shared_ptr<State> state_;
};

}  // namespace choreo::document::persistence
