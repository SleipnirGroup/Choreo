// Copyright (c) Choreo contributors

#pragma once

#include <coroutine>
#include <exception>
#include <functional>
#include <iostream>
#include <list>
#include <memory>
#include <stdexcept>
#include <stop_token>
#include <utility>

#include <coro/task.hpp>

#include "choreo/util/sequential_executor.hpp"

namespace choreo::async {

// The task owner and executor must remain alive until the posted continuation
// runs. Posting is always deferred, even when called from the executor.
class ExecutorDispatch {
 public:
  explicit ExecutorDispatch(choreo::util::SequentialExecutor& executor)
      : executor_{executor} {}

  ExecutorDispatch(const ExecutorDispatch&) = delete;
  ExecutorDispatch& operator=(const ExecutorDispatch&) = delete;
  ~ExecutorDispatch() {
    if (state_) {
      if (!executor_.IsCurrent()) {
        std::cerr << "executor dispatch destroyed outside its executor\n";
        std::terminate();
      }
      state_->continuation = {};
    }
  }

  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> continuation) {
    if (!executor_.IsCurrent()) {
      throw std::logic_error("executor dispatch requires its executor context");
    }
    state_ = std::make_shared<State>(continuation);
    executor_.Post([state = state_] {
      if (auto continuation = std::exchange(state->continuation, {})) {
        continuation.resume();
      }
    });
  }
  void await_resume() const noexcept {}

 private:
  struct State {
    explicit State(std::coroutine_handle<> handle) : continuation{handle} {}
    std::coroutine_handle<> continuation;
  };

  choreo::util::SequentialExecutor& executor_;
  std::shared_ptr<State> state_;
};

// Tasks and their continuations must run on the executor. The scope and
// executor must outlive all tasks; Join can be used to await their completion.
class AsyncTaskScope {
 public:
  using ErrorHandler = std::function<void(std::exception_ptr)>;

  AsyncTaskScope(choreo::util::SequentialExecutor& executor,
                 ErrorHandler errorHandler)
      : executor_{executor}, errorHandler_{std::move(errorHandler)} {
    if (!errorHandler_) {
      throw std::invalid_argument("task scope requires an error handler");
    }
  }

  ~AsyncTaskScope() {
    if (active_ != 0) {
      std::cerr << "task scope destroyed before its tasks completed\n";
      std::terminate();
    }
  }

  AsyncTaskScope(const AsyncTaskScope&) = delete;
  AsyncTaskScope& operator=(const AsyncTaskScope&) = delete;

  void Start(coro::task<void> task) {
    RequireContext();
    if (closed_) {
      throw std::logic_error("task scope is closed");
    }
    if (!task.handle()) {
      throw std::invalid_argument("task scope cannot start an empty task");
    }
    Reap();
    auto root = Track(std::move(task));
    root.handle.promise().scope = this;
    roots_.push_back(std::move(root));
    ++active_;
    roots_.back().handle.resume();
    Reap();
  }

  std::stop_token StopToken() const noexcept { return stopSource_.get_token(); }

  void Close(bool requestStop = false) {
    RequireContext();
    closed_ = true;
    if (requestStop) {
      stopSource_.request_stop();
    }
  }

  coro::task<void> Join() {
    RequireContext();
    if (!closed_) {
      throw std::logic_error("task scope must be closed before joining");
    }
    co_await Idle{*this};
    Reap();
  }

 private:
  struct Root {
    struct promise_type {
      AsyncTaskScope* scope = nullptr;
      std::exception_ptr error;
      bool complete = false;

      Root get_return_object() noexcept {
        return Root{std::coroutine_handle<promise_type>::from_promise(*this)};
      }
      std::suspend_always initial_suspend() noexcept { return {}; }

      struct FinalAwaiter {
        bool await_ready() const noexcept { return false; }
        std::coroutine_handle<> await_suspend(
            std::coroutine_handle<promise_type> handle) const noexcept {
          auto& promise = handle.promise();
          promise.complete = true;
          return promise.scope->Finished(promise.error);
        }
        void await_resume() const noexcept {}
      };

      FinalAwaiter final_suspend() noexcept { return {}; }
      void return_void() noexcept {}
      void unhandled_exception() noexcept { error = std::current_exception(); }
    };

    explicit Root(std::coroutine_handle<promise_type> handle) noexcept
        : handle{handle} {}
    Root(Root&& other) noexcept : handle{std::exchange(other.handle, {})} {}
    Root(const Root&) = delete;
    Root& operator=(const Root&) = delete;
    ~Root() {
      if (handle) {
        handle.destroy();
      }
    }

    std::coroutine_handle<promise_type> handle;
  };

  struct Idle {
    AsyncTaskScope& scope;
    std::coroutine_handle<> continuation;

    ~Idle() {
      if (continuation) {
        if (!scope.executor_.IsCurrent()) {
          std::cerr << "task scope join destroyed outside its executor\n";
          std::terminate();
        }
        if (scope.waiter_ == continuation) {
          scope.waiter_ = {};
        }
      }
    }

    bool await_ready() const noexcept { return scope.active_ == 0; }
    void await_suspend(std::coroutine_handle<> handle) {
      if (scope.waiter_) {
        throw std::logic_error("task scope already has a joiner");
      }
      continuation = handle;
      scope.waiter_ = handle;
    }
    void await_resume() const noexcept {}
  };

  static Root Track(coro::task<void> task) { co_await std::move(task); }

  void RequireContext() const {
    if (!executor_.IsCurrent() || finishing_) {
      throw std::logic_error("task scope requires its executor context");
    }
  }

  std::coroutine_handle<> Finished(std::exception_ptr error) noexcept {
    if (!executor_.IsCurrent()) {
      std::cerr << "task scope completed outside its executor context\n";
      std::terminate();
    }
    finishing_ = true;
    if (error) {
      try {
        errorHandler_(error);
      } catch (const std::exception& exception) {
        std::cerr << "task scope error handler failed: " << exception.what()
                  << '\n';
        ReportError(error);
      } catch (...) {
        std::cerr << "task scope error handler failed\n";
        ReportError(error);
      }
    }
    finishing_ = false;
    --active_;
    if (active_ == 0 && waiter_) {
      return std::exchange(waiter_, {});
    }
    return std::noop_coroutine();
  }

  static void ReportError(std::exception_ptr error) noexcept {
    try {
      std::rethrow_exception(error);
    } catch (const std::exception& exception) {
      std::cerr << "task failed: " << exception.what() << '\n';
    } catch (...) {
      std::cerr << "task failed with an unknown exception\n";
    }
  }

  void Reap() {
    roots_.remove_if(
        [](const Root& root) { return root.handle.promise().complete; });
  }

  choreo::util::SequentialExecutor& executor_;
  ErrorHandler errorHandler_;
  std::list<Root> roots_;
  std::stop_source stopSource_;
  std::coroutine_handle<> waiter_;
  std::size_t active_ = 0;
  bool closed_ = false;
  bool finishing_ = false;
};

}  // namespace choreo::async
