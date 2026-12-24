// Copyright (c) Choreo contributors

#include "choreo/application/runtime.hpp"

#include <atomic>
#include <deque>
#include <future>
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

using SequentialExecutor = document::application::SequentialExecutor;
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

class WpiLoopExecutor final : public SequentialExecutor {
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
      : errorHandler{taskErrorHandler ? std::move(taskErrorHandler)
                                      : TaskErrorHandler{ReportTaskError}},
        executor{eventLoop, errorHandler},
        server{eventLoop, std::move(serverOptions)},
        documents{std::move(initialDocument), executor} {
    std::exception_ptr error;
    eventLoop.ExecSync([&](wpi::net::uv::Loop&) {
      try {
        filesystemQueue =
            std::make_unique<document::filesystem::FilesystemQueue>(executor);
        persistence =
            std::make_unique<document::persistence::PersistenceService>(
                documents, executor, *filesystemQueue);
        workspace = std::make_unique<document::workspace::WorkspaceService>(
            documents, executor, *filesystemQueue);
      } catch (...) {
        error = std::current_exception();
        if (filesystemQueue) {
          filesystemQueue->Shutdown();
        }
      }
    });
    if (error) {
      if (filesystemQueue) {
        filesystemQueue->WaitForWorker();
      }
      std::rethrow_exception(error);
    }
  }

  void CleanupFilesystem() {
    if (filesystemStopped) {
      return;
    }
    std::promise<void> drained;
    auto drainedFuture = drained.get_future();
    std::exception_ptr error;
    eventLoop.ExecSync([&](wpi::net::uv::Loop&) {
      try {
        if (persistence) {
          persistence->Quiesce();
        }
        if (workspace) {
          const auto result = workspace->Shutdown();
          if (const auto* workspaceError =
                  std::get_if<document::workspace::WorkspaceError>(&result);
              workspaceError &&
              workspaceError->code !=
                  document::workspace::WorkspaceErrorCode::workspace_stopped) {
            throw std::runtime_error(workspaceError->message);
          }
        }
        filesystemQueue->Enqueue([&drained] { drained.set_value(); });
      } catch (...) {
        error = std::current_exception();
      }
    });
    if (error) {
      std::rethrow_exception(error);
    }
    drainedFuture.get();
    eventLoop.ExecSync(
        [&](wpi::net::uv::Loop&) { filesystemQueue->Shutdown(); });
    filesystemQueue->WaitForWorker();
    filesystemStopped = true;
  }

  wpi::net::EventLoopRunner eventLoop;
  TaskErrorHandler errorHandler;
  WpiLoopExecutor executor;
  api::ApiServer server;
  std::unique_ptr<document::filesystem::FilesystemQueue> filesystemQueue;
  document::application::DocumentCoordinator documents;
  std::unique_ptr<document::persistence::PersistenceService> persistence;
  std::unique_ptr<document::workspace::WorkspaceService> workspace;
  std::mutex lifecycleMutex;
  std::atomic_bool running{false};
  bool stopping = false;
  bool servicesQuiesced = false;
  bool filesystemStopped = false;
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
    const auto error = std::current_exception();
    std::cerr << "application runtime destroyed without a successful stop; "
                 "unsaved work may be lost\n";
    try {
      impl_->errorHandler(error);
    } catch (...) {
      ReportTaskError(std::current_exception());
    }
    try {
      Stop(true);
    } catch (...) {
      ReportTaskError(std::current_exception());
      try {
        impl_->CleanupFilesystem();
      } catch (...) {
        ReportTaskError(std::current_exception());
      }
    }
  }
}

api::ApiServer& ApplicationRuntime::Server() noexcept {
  return impl_->server;
}

document::application::DocumentCoordinator&
ApplicationRuntime::Documents() noexcept {
  return impl_->documents;
}

document::workspace::WorkspaceService&
ApplicationRuntime::Workspace() noexcept {
  return *impl_->workspace;
}

document::persistence::PersistenceService&
ApplicationRuntime::Persistence() noexcept {
  return *impl_->persistence;
}

document::application::SequentialExecutor&
ApplicationRuntime::Executor() noexcept {
  return impl_->executor;
}

void ApplicationRuntime::Start() {
  std::scoped_lock lock{impl_->lifecycleMutex};
  if (impl_->stopped || impl_->stopping) {
    throw std::logic_error("application runtime cannot restart after stop");
  }
  if (impl_->running) {
    throw std::logic_error("application runtime is already running");
  }
  impl_->server.Start();
  impl_->running = true;
}

void ApplicationRuntime::Stop(bool discardInMemoryProject) {
  if (impl_->executor.IsCurrent()) {
    throw std::logic_error("application runtime must stop off its event loop");
  }

  std::scoped_lock lock{impl_->lifecycleMutex};
  if (impl_->stopped) {
    return;
  }

  const auto requireSavedOrDiscarded = [&] {
    if (discardInMemoryProject) {
      return;
    }
    const auto files = impl_->documents.GetProjectFiles();
    if (const auto* error =
            std::get_if<document::application::CoordinatorError>(&files)) {
      if (error->code !=
          document::application::CoordinatorErrorCode::project_closed) {
        throw std::runtime_error(error->message);
      }
    } else if (!std::get<std::optional<document::persistence::DocumentFiles>>(
                   files)) {
      throw std::runtime_error(
          "in-memory project must be saved or explicitly discarded "
          "before shutdown");
    }
  };
  std::exception_ptr shutdownException;
  if (!impl_->servicesQuiesced) {
    impl_->eventLoop.ExecSync([&](wpi::net::uv::Loop&) {
      try {
        requireSavedOrDiscarded();
        impl_->persistence->Quiesce();
        const auto result = impl_->workspace->Shutdown();
        if (const auto* error =
                std::get_if<document::workspace::WorkspaceError>(&result)) {
          throw std::runtime_error(error->message);
        }
      } catch (...) {
        shutdownException = std::current_exception();
      }
    });
    if (shutdownException) {
      std::rethrow_exception(shutdownException);
    }
    impl_->servicesQuiesced = true;
  }
  impl_->server.Stop();
  impl_->running = false;
  impl_->stopping = true;
  impl_->workspace->WaitForWorkers();
  std::promise<void> drained;
  auto drainedFuture = drained.get_future();
  impl_->executor.Post([&drained] { drained.set_value(); });
  drainedFuture.get();
  impl_->eventLoop.ExecSync([&](wpi::net::uv::Loop&) {
    try {
      requireSavedOrDiscarded();
      const auto result = impl_->documents.QuiesceChanges();
      if (const auto* error =
              std::get_if<document::application::CoordinatorError>(&result)) {
        throw std::runtime_error(error->message);
      }
    } catch (...) {
      shutdownException = std::current_exception();
    }
  });
  if (shutdownException) {
    std::rethrow_exception(shutdownException);
  }
  using FlushResult = document::application::OperationResult<std::monostate>;
  std::promise<FlushResult> flushed;
  auto flushedFuture = flushed.get_future();
  impl_->executor.Post([&] {
    try {
      impl_->persistence->Flush([&flushed](FlushResult result) {
        flushed.set_value(std::move(result));
      });
    } catch (...) {
      flushed.set_exception(std::current_exception());
    }
  });
  const auto flushResult = flushedFuture.get();
  if (const auto* error =
          std::get_if<document::application::CoordinatorError>(&flushResult)) {
    throw std::runtime_error(error->message);
  }
  impl_->eventLoop.ExecSync([&](wpi::net::uv::Loop&) {
    try {
      const auto persistenceResult = impl_->persistence->Shutdown();
      if (const auto* error =
              std::get_if<document::application::CoordinatorError>(
                  &persistenceResult)) {
        throw std::runtime_error(error->message);
      }
    } catch (...) {
      shutdownException = std::current_exception();
    }
  });
  if (shutdownException) {
    std::rethrow_exception(shutdownException);
  }
  impl_->eventLoop.ExecSync(
      [&](wpi::net::uv::Loop&) { impl_->filesystemQueue->Shutdown(); });
  impl_->filesystemQueue->WaitForWorker();
  impl_->filesystemStopped = true;
  impl_->eventLoop.ExecSync([&](wpi::net::uv::Loop&) {
    try {
      const auto result = impl_->documents.Shutdown();
      if (const auto* error =
              std::get_if<document::application::CoordinatorError>(&result)) {
        throw std::runtime_error(error->message);
      }
    } catch (...) {
      shutdownException = std::current_exception();
    }
    if (shutdownException) {
      return;
    }
    try {
      impl_->executor.ShutdownOnLoop();
    } catch (...) {
      if (!shutdownException) {
        shutdownException = std::current_exception();
      }
    }
  });
  if (shutdownException) {
    std::rethrow_exception(shutdownException);
  }
  impl_->workspace.reset();
  impl_->eventLoop.Stop();
  impl_->stopped = true;
}

bool ApplicationRuntime::IsRunning() const noexcept {
  return impl_->running;
}

}  // namespace choreo::application
