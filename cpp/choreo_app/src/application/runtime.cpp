// Copyright (c) Choreo contributors

#include "choreo/application/runtime.hpp"

#include <atomic>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>

#include "choreo/async/callback.hpp"
#include "choreo/async/task_scope.hpp"
#include "choreo/wpilib/loop_executor.hpp"
#include "wpi/net/EventLoopRunner.hpp"

namespace choreo::application {
namespace {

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

}  // namespace

struct ApplicationRuntime::Impl {
  Impl(document::DocumentContent initialDocument,
       api::ServerOptions serverOptions, TaskErrorHandler taskErrorHandler)
      : errorHandler{taskErrorHandler ? std::move(taskErrorHandler)
                                      : TaskErrorHandler{ReportTaskError}},
        executor{eventLoop, errorHandler},
        server{eventLoop, executor, std::move(serverOptions)},
        documents{std::move(initialDocument), executor},
        operations{documents, executor, errorHandler} {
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
    if (!operationsClosed) {
      eventLoop.ExecSync([&](wpi::net::uv::Loop&) { operations.Close(); });
      operationsClosed = true;
    }
    if (!operationsDrained) {
      server.Stop();
      RunShutdownTask(operations.Join());
      operationsDrained = true;
    }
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
      } catch (...) {
        error = std::current_exception();
      }
    });
    if (error) {
      std::rethrow_exception(error);
    }
    RunShutdownTask(DrainFilesystem());
    eventLoop.ExecSync(
        [&](wpi::net::uv::Loop&) { filesystemQueue->Shutdown(); });
    filesystemQueue->WaitForWorker();
    filesystemStopped = true;
  }

  void RequireSavedOrDiscarded(bool discardInMemoryProject) {
    if (discardInMemoryProject) {
      return;
    }
    const auto files = documents.GetProjectFiles();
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
  }

  coro::task<void> DrainFilesystem() {
    using DrainAwaiter = async::CallbackAwaiter<std::monostate>;
    auto drained = co_await DrainAwaiter{
        executor, {}, [this](DrainAwaiter::Completion completion) {
          filesystemQueue->AfterProjectTransition(
              [this, completion = std::move(completion)]() mutable {
                try {
                  filesystemQueue->Enqueue(
                      [completion] { completion(std::monostate{}); });
                } catch (...) {
                  completion(async::CallbackFailure{std::current_exception()});
                }
              });
        }};
    if (const auto* failure = std::get_if<async::CallbackFailure>(&drained)) {
      std::rethrow_exception(failure->Error());
    }
    if (std::holds_alternative<async::CallbackCancelled>(drained)) {
      throw std::logic_error("critical filesystem drain was cancelled");
    }
  }

  coro::task<void> FinalizePersistence(bool discardUnsaved) {
    if (!servicesQuiesced) {
      persistence->Quiesce();
      const auto result = workspace->Shutdown();
      if (const auto* error =
              std::get_if<document::workspace::WorkspaceError>(&result)) {
        throw std::runtime_error(error->message);
      }
      servicesQuiesced = true;
    }
    co_await DrainFilesystem();
    RequireSavedOrDiscarded(discardUnsaved);
    const auto quiesced = documents.QuiesceChanges();
    if (const auto* error =
            std::get_if<document::application::CoordinatorError>(&quiesced)) {
      throw std::runtime_error(error->message);
    }

    const auto result = co_await persistence->FlushAsync();
    if (const auto* error =
            std::get_if<document::application::CoordinatorError>(&result)) {
      if (!discardUnsaved || !saveFailureReported) {
        saveFailureReported = true;
        throw std::runtime_error(error->message);
      }
    }
    const auto stopped = persistence->Shutdown();
    if (const auto* error =
            std::get_if<document::application::CoordinatorError>(&stopped)) {
      throw std::runtime_error(error->message);
    }
  }

  static coro::task<void> CompleteShutdownTask(coro::task<void> task,
                                               std::promise<void>& done) {
    co_await std::move(task);
    done.set_value();
  }

  void RunShutdownTask(coro::task<void> task) {
    std::promise<void> finished;
    auto finishedFuture = finished.get_future();
    async::AsyncTaskScope scope{
        executor, [&finished](auto error) { finished.set_exception(error); }};
    executor.Post([&] {
      try {
        scope.Start(CompleteShutdownTask(std::move(task), finished));
      } catch (...) {
        finished.set_exception(std::current_exception());
      }
      scope.Close();
    });
    std::exception_ptr error;
    try {
      finishedFuture.get();
    } catch (...) {
      error = std::current_exception();
    }
    std::promise<void> drained;
    auto drainedFuture = drained.get_future();
    executor.Post([&] {
      try {
        auto joined = scope.Join();
        joined.resume();
        if (!joined.is_ready()) {
          throw std::logic_error("shutdown task did not finish at its barrier");
        }
        joined.promise().result();
        drained.set_value();
      } catch (...) {
        drained.set_exception(std::current_exception());
      }
    });
    drainedFuture.get();
    if (error) {
      std::rethrow_exception(error);
    }
  }

  wpi::net::EventLoopRunner eventLoop;
  TaskErrorHandler errorHandler;
  wpi_async::LoopExecutor executor;
  api::ApiServer server;
  std::unique_ptr<document::filesystem::FilesystemQueue> filesystemQueue;
  document::application::DocumentCoordinator documents;
  document::application::ServiceOperations operations;
  std::unique_ptr<document::persistence::PersistenceService> persistence;
  std::unique_ptr<document::workspace::WorkspaceService> workspace;
  std::mutex lifecycleMutex;
  std::atomic_bool running{false};
  bool stopping = false;
  bool operationsClosed = false;
  bool operationsDrained = false;
  bool servicesQuiesced = false;
  bool saveFailureReported = false;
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

document::application::ServiceOperations&
ApplicationRuntime::Operations() noexcept {
  return impl_->operations;
}

document::application::SequentialExecutor&
ApplicationRuntime::Executor() noexcept {
  return impl_->executor;
}

void ApplicationRuntime::Start() {
  if (impl_->executor.IsCurrent()) {
    throw std::logic_error("application runtime must start off its event loop");
  }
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

void ApplicationRuntime::Stop(bool discardUnsaved) {
  if (impl_->executor.IsCurrent()) {
    throw std::logic_error("application runtime must stop off its event loop");
  }

  std::scoped_lock lock{impl_->lifecycleMutex};
  if (impl_->stopped) {
    return;
  }

  std::exception_ptr shutdownException;
  if (!impl_->operationsClosed) {
    impl_->eventLoop.ExecSync([&](wpi::net::uv::Loop&) {
      try {
        impl_->RequireSavedOrDiscarded(discardUnsaved);
        impl_->operations.Close();
      } catch (...) {
        shutdownException = std::current_exception();
      }
    });
    if (shutdownException) {
      std::rethrow_exception(shutdownException);
    }
    impl_->operationsClosed = true;
  }
  if (!impl_->stopping) {
    impl_->server.Stop();
    impl_->running = false;
    impl_->stopping = true;
  }
  if (!impl_->operationsDrained) {
    impl_->RunShutdownTask(impl_->operations.Join());
    impl_->operationsDrained = true;
  }
  impl_->RunShutdownTask(impl_->FinalizePersistence(discardUnsaved));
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
