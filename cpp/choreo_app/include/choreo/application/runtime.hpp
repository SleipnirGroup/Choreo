// Copyright (c) Choreo contributors

#pragma once

#include <exception>
#include <functional>
#include <memory>

#include "choreo/api/server.hpp"
#include "choreo/document/document_coordinator.hpp"
#include "choreo/document/document_workspace.hpp"
#include "choreo/document/persistence_service.hpp"
#include "choreo/document/service_operations.hpp"

namespace choreo::application {

class ApplicationRuntime {
 public:
  using TaskErrorHandler = std::function<void(std::exception_ptr)>;

  ApplicationRuntime(document::DocumentContent initialDocument,
                     api::ServerOptions serverOptions = {},
                     TaskErrorHandler taskErrorHandler = {});
  ~ApplicationRuntime() noexcept;

  ApplicationRuntime(const ApplicationRuntime&) = delete;
  ApplicationRuntime& operator=(const ApplicationRuntime&) = delete;
  ApplicationRuntime(ApplicationRuntime&&) = delete;
  ApplicationRuntime& operator=(ApplicationRuntime&&) = delete;

  // Configure routes before Start(); the runtime owns server lifecycle.
  api::ApiServer& Server() noexcept;
  document::application::DocumentCoordinator& Documents() noexcept;
  document::workspace::WorkspaceService& Workspace() noexcept;
  document::persistence::PersistenceService& Persistence() noexcept;
  document::application::ServiceOperations& Operations() noexcept;
  document::application::SequentialExecutor& Executor() noexcept;

  void Start();
  // The application must successfully Stop before destruction. A project
  // without file paths requires an explicit save or discard. After a reported
  // save failure, passing true permits shutdown even if a retry fails.
  void Stop(bool discardUnsaved = false);
  bool IsRunning() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace choreo::application
