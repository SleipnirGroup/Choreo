// Copyright (c) Choreo contributors

#include "choreo/application/runtime.hpp"

#include <atomic>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

#include "wpi/net/EventLoopRunner.hpp"
#include "wpi/net/uv/Async.hpp"

namespace choreo::application {
namespace {

using SerializedExecutor = document::application::SerializedExecutor;
using TaskErrorHandler = ApplicationRuntime::TaskErrorHandler;

void ReportTaskError(std::exception_ptr error) {
  try {
    if (error) {
      std::rethrow_exception(error);
    }
  } catch (const std::exception& exception) {
    std::cerr << "application event-loop task failed: " << exception.what()
              << '\n';
  } catch (...) {
    std::cerr << "application event-loop task failed with an unknown error\n";
  }
}

class WpiLoopExecutor final : public SerializedExecutor {
 public:
  WpiLoopExecutor(wpi::net::EventLoopRunner& eventLoop,
                  TaskErrorHandler taskErrorHandler)
      : eventLoop_{eventLoop},
        taskErrorHandler_{taskErrorHandler
                              ? std::move(taskErrorHandler)
                              : TaskErrorHandler{ReportTaskError}} {
    bool initialized = false;
    std::exception_ptr initializationError;
    eventLoop_.ExecSync([&](wpi::net::uv::Loop& loop) {
      try {
        loop_ = loop.shared_from_this();
        async_ = wpi::net::uv::Async<>::Create(loop);
        if (async_) {
          async_->wakeup.connect([this] { Drain(); });
          initialized = true;
        }
      } catch (...) {
        initializationError = std::current_exception();
        if (async_) {
          async_->Close();
          async_.reset();
        }
      }
    });
    if (initializationError) {
      std::rethrow_exception(initializationError);
    }
    if (!initialized) {
      throw std::runtime_error("failed to create event-loop task dispatcher");
    }
  }

  ~WpiLoopExecutor() override {
    if (!async_) {
      return;
    }
    if (IsCurrent()) {
      ShutdownOnLoop();
      return;
    }
    eventLoop_.ExecSync([this](wpi::net::uv::Loop&) { ShutdownOnLoop(); });
  }

  void Post(Task task) override {
    if (!task) {
      throw std::invalid_argument("event-loop task cannot be empty");
    }

    std::scoped_lock lock{mutex_};
    if (!accepting_ || !async_) {
      throw std::logic_error("event-loop executor is stopped");
    }
    tasks_.push_back(std::move(task));
    async_->UnsafeSend();
  }

  bool IsCurrent() const noexcept override {
    return loop_ && loop_->GetThreadId() == std::this_thread::get_id();
  }

  void ShutdownOnLoop() {
    if (!IsCurrent()) {
      throw std::logic_error(
          "event-loop executor shutdown must run on its loop");
    }

    std::shared_ptr<wpi::net::uv::Async<>> async;
    {
      std::scoped_lock lock{mutex_};
      accepting_ = false;
      tasks_.clear();
      async = std::move(async_);
    }
    if (async) {
      async->Close();
    }
  }

 private:
  void Drain() {
    std::deque<Task> tasks;
    {
      std::scoped_lock lock{mutex_};
      tasks.swap(tasks_);
    }
    for (auto& task : tasks) {
      try {
        task();
      } catch (...) {
        try {
          taskErrorHandler_(std::current_exception());
        } catch (...) {
          ReportTaskError(std::current_exception());
        }
      }
    }
  }

  wpi::net::EventLoopRunner& eventLoop_;
  std::shared_ptr<wpi::net::uv::Loop> loop_;
  std::shared_ptr<wpi::net::uv::Async<>> async_;
  TaskErrorHandler taskErrorHandler_;
  std::mutex mutex_;
  std::deque<Task> tasks_;
  bool accepting_ = true;
};

}  // namespace

struct ApplicationRuntime::Impl {
  Impl(document::DocumentContent initialDocument,
       api::ServerOptions serverOptions, TaskErrorHandler taskErrorHandler)
      : executor{eventLoop, std::move(taskErrorHandler)},
        server{eventLoop, std::move(serverOptions)},
        documents{std::move(initialDocument), executor} {}

  wpi::net::EventLoopRunner eventLoop;
  WpiLoopExecutor executor;
  api::ApiServer server;
  document::application::DocumentCoordinator documents;
  std::mutex lifecycleMutex;
  std::atomic_bool running{false};
  bool stopped = false;
};

ApplicationRuntime::ApplicationRuntime(
    document::DocumentContent initialDocument, api::ServerOptions serverOptions,
    TaskErrorHandler taskErrorHandler)
    : impl_{std::make_unique<Impl>(std::move(initialDocument),
                                   std::move(serverOptions),
                                   std::move(taskErrorHandler))} {}

ApplicationRuntime::~ApplicationRuntime() noexcept {
  if (impl_->executor.IsCurrent()) {
    std::cerr << "application runtime must be destroyed off its event loop\n";
    std::terminate();
  }
  try {
    Stop();
  } catch (...) {
    ReportTaskError(std::current_exception());
  }
}

api::ApiServer& ApplicationRuntime::Server() noexcept {
  return impl_->server;
}

document::application::DocumentCoordinator&
ApplicationRuntime::Documents() noexcept {
  return impl_->documents;
}

document::application::SerializedExecutor&
ApplicationRuntime::Executor() noexcept {
  return impl_->executor;
}

void ApplicationRuntime::Start() {
  std::scoped_lock lock{impl_->lifecycleMutex};
  if (impl_->stopped) {
    throw std::logic_error("application runtime cannot restart after stop");
  }
  if (impl_->running) {
    throw std::logic_error("application runtime is already running");
  }
  impl_->server.Start();
  impl_->running = true;
}

void ApplicationRuntime::Stop() {
  if (impl_->executor.IsCurrent()) {
    throw std::logic_error("application runtime must stop off its event loop");
  }

  std::scoped_lock lock{impl_->lifecycleMutex};
  if (impl_->stopped) {
    return;
  }

  impl_->server.Stop();
  std::exception_ptr shutdownException;
  impl_->eventLoop.ExecSync([&](wpi::net::uv::Loop&) {
    try {
      impl_->documents.Shutdown();
    } catch (...) {
      shutdownException = std::current_exception();
    }
    try {
      impl_->executor.ShutdownOnLoop();
    } catch (...) {
      if (!shutdownException) {
        shutdownException = std::current_exception();
      }
    }
  });
  impl_->eventLoop.Stop();
  impl_->running = false;
  impl_->stopped = true;
  if (shutdownException) {
    std::rethrow_exception(shutdownException);
  }
}

bool ApplicationRuntime::IsRunning() const noexcept {
  return impl_->running;
}

}  // namespace choreo::application
