// Copyright (c) Choreo contributors

#pragma once

#include <coroutine>
#include <exception>
#include <functional>
#include <memory>
#include <stdexcept>
#include <stop_token>
#include <utility>

#include <coro/task.hpp>

#include "choreo/async/callback.hpp"
#include "choreo/async/task_scope.hpp"
#include "choreo/document/filesystem_queue.hpp"

namespace choreo::document::filesystem::detail {

// Only these awaiters and nested tasks using them preserve operation context
// and lifetime across suspension.
class CoroutineOperation
    : public std::enable_shared_from_this<CoroutineOperation> {
 public:
  using ErrorHandler = std::function<void(std::exception_ptr)>;

  CoroutineOperation(FilesystemQueue& queue,
                     application::SequentialExecutor& executor,
                     ErrorHandler onError)
      : queue_{queue},
        executor_{executor},
        onError_{std::move(onError)},
        scope_{executor,
               [this](std::exception_ptr error) { onError_(error); }} {}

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

  class Deferred {
   public:
    explicit Deferred(CoroutineOperation& operation) : operation_{operation} {}

    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> continuation) {
      auto owner = operation_.shared_from_this();
      operation_.executor_.Post([owner, continuation] {
        owner->queue_.ContinueOperation(
            owner, [continuation] { continuation.resume(); });
      });
    }
    void await_resume() const noexcept {}

   private:
    CoroutineOperation& operation_;
  };

  Deferred Defer() { return Deferred{*this}; }

  template <typename T>
  auto OnCallback(
      std::stop_token stop,
      typename choreo::async::CallbackAwaiter<T>::Register registration) {
    using Awaiter = choreo::async::CallbackAwaiter<T>;
    std::weak_ptr<CoroutineOperation> weak = shared_from_this();
    return Awaiter{
        executor_, stop, std::move(registration),
        [weak](std::coroutine_handle<> continuation) {
          auto owner = weak.lock();
          if (!owner) {
            throw std::logic_error("filesystem coroutine owner expired");
          }
          owner->queue_.ContinueOperation(
              owner, [continuation] { continuation.resume(); });
        }};
  }

  template <typename Factory>
  static void Enqueue(FilesystemQueue& queue,
                      application::SequentialExecutor& executor,
                      OperationPurpose purpose, Factory factory,
                      ErrorHandler onError,
                      std::set<std::string> affectedTrajectories = {}) {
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
        purpose, std::move(affectedTrajectories));
  }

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
  template <typename Result, typename Factory>
  static coro::task<void> RunResult(
      Factory factory, CoroutineOperation& operation,
      typename choreo::async::CallbackAwaiter<
          std::shared_ptr<Result>>::Completion completion) {
    auto result = std::make_shared<Result>(co_await factory(operation));
    operation.queue_.AfterOperation(
        [completion = std::move(completion), result] { completion(result); });
  }

  void Release() {
    if (std::exchange(retained_, false)) {
      queue_.ReleaseOperation(shared_from_this());
    }
  }

  coro::task<void> Run() {
    struct ReleaseOnExit {
      CoroutineOperation& operation;
      ~ReleaseOnExit() { operation.Release(); }
    } release{*this};
    co_await std::move(task_);
  }

  FilesystemQueue& queue_;
  application::SequentialExecutor& executor_;
  ErrorHandler onError_;
  coro::task<void> task_;
  choreo::async::AsyncTaskScope scope_;
  bool retained_ = false;
};

}  // namespace choreo::document::filesystem::detail
