// Copyright (c) Choreo contributors

#pragma once

#include <coroutine>
#include <exception>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>

#include <coro/task.hpp>

#include "choreo/async/callback.hpp"
#include "choreo/async/task_scope.hpp"
#include "choreo/document/filesystem_queue.hpp"

namespace choreo::document::filesystem::detail {

// Worker phases and nested tasks using them retain the operation across
// suspension.
class CoroutineOperation
    : public std::enable_shared_from_this<CoroutineOperation> {
 public:
  using ErrorHandler = std::function<void(std::exception_ptr)>;

  CoroutineOperation(FilesystemQueue& queue,
                     application::SequentialExecutor& executor,
                     ErrorHandler onError)
      : queue_{queue},
        onError_{std::move(onError)},
        scope_{executor,
               [this](std::exception_ptr error) { onError_(error); }} {}

  // Suspend until the worker phase completes on the executor; return its
  // captured exception to the coroutine.
  class WorkerPhase {
   public:
    WorkerPhase(CoroutineOperation& operation, FilesystemQueue::Work work)
        : operation_{operation}, work_{std::move(work)} {}

    bool await_ready() const noexcept { return false; }

    void await_suspend(std::coroutine_handle<> continuation) {
      auto owner = operation_.shared_from_this();
      operation_.queue_.RunPhase(
          std::move(work_), [this, owner, continuation](std::exception_ptr e) {
            error_ = e;
            continuation.resume();
          });
    }

    std::exception_ptr await_resume() const noexcept { return error_; }

   private:
    CoroutineOperation& operation_;
    FilesystemQueue::Work work_;
    std::exception_ptr error_;
  };

  WorkerPhase OnWorker(FilesystemQueue::Work work) {
    return WorkerPhase{*this, std::move(work)};
  }

  // Queue and own the task through completion, retaining its operation across
  // worker phases and reporting uncaught task errors to onError.
  template <typename Factory>
  static void Enqueue(FilesystemQueue& queue,
                      application::SequentialExecutor& executor,
                      OperationPurpose purpose, Factory factory,
                      ErrorHandler onError) {
    auto operation = std::make_shared<CoroutineOperation>(queue, executor,
                                                          std::move(onError));
    operation->task_ = factory(*operation);
    queue.Enqueue(
        [operation] {
          operation->queue_.RetainOperation(operation);
          operation->retained_ = true;
          try {
            operation->scope_.Start(operation->Run());
            operation->scope_.Close();
          } catch (...) {
            operation->Release();
            operation->onError_(std::current_exception());
          }
        },
        purpose);
  }

  // Enqueue a task and await its result after the filesystem operation ends.
  // Convert task errors with onError and propagate callback failures.
  template <typename Result, typename Factory, typename OnError>
  static coro::task<Result> Submit(FilesystemQueue& queue,
                                   application::SequentialExecutor& executor,
                                   OperationPurpose purpose, Factory factory,
                                   OnError onError) {
    using Awaiter = choreo::async::CallbackAwaiter<std::shared_ptr<Result>>;
    auto outcome = co_await Awaiter{
        executor,
        {},
        [&queue, &executor, purpose, factory = std::move(factory),
         onError = std::move(onError)](
            typename Awaiter::Completion completion) mutable {
          Enqueue(
              queue, executor, purpose,
              [factory = std::move(factory), completion](auto& execution) {
                return RunResult<Result>(factory, execution, completion);
              },
              [&queue, completion,
               onError = std::move(onError)](std::exception_ptr error) {
                auto result = std::make_shared<Result>(onError(error));
                if (queue.InOperationCallback()) {
                  queue.AfterOperation(
                      [completion, result] { completion(result); });
                } else {
                  completion(result);
                }
              });
        }};
    if (const auto* failure =
            std::get_if<choreo::async::CallbackFailure>(&outcome)) {
      std::rethrow_exception(failure->Error());
    }
    if (std::holds_alternative<choreo::async::CallbackCancelled>(outcome)) {
      throw std::logic_error("filesystem operation wait was cancelled");
    }
    co_return std::move(*std::get<std::shared_ptr<Result>>(outcome));
  }

 private:
  // Deliver the task result after releasing the operation's active slot.
  template <typename Result, typename Factory>
  static coro::task<void> RunResult(
      Factory factory, CoroutineOperation& operation,
      typename choreo::async::CallbackAwaiter<
          std::shared_ptr<Result>>::Completion completion) {
    auto result = std::make_shared<Result>(co_await factory(operation));
    operation.queue_.AfterOperation(
        [completion = std::move(completion), result] { completion(result); });
  }

  // Release the retained queue slot once, from the operation callback.
  void Release() {
    if (std::exchange(retained_, false)) {
      queue_.ReleaseOperation(shared_from_this());
    }
  }

  // Run the owned task and release its slot on either success or failure.
  coro::task<void> Run() {
    struct ReleaseOnExit {
      CoroutineOperation& operation;
      ~ReleaseOnExit() { operation.Release(); }
    } release{*this};
    co_await std::move(task_);
  }

  FilesystemQueue& queue_;
  ErrorHandler onError_;
  coro::task<void> task_;
  choreo::async::AsyncTaskScope scope_;
  bool retained_ = false;
};

}  // namespace choreo::document::filesystem::detail
