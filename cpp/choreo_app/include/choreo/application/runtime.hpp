// Copyright (c) Choreo contributors

#pragma once

#include <exception>
#include <functional>
#include <memory>

#include "choreo/api/server.hpp"
#include "choreo/document/document_coordinator.hpp"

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
  document::application::SerializedExecutor& Executor() noexcept;

  void Start();
  void Stop();
  bool IsRunning() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace choreo::application
