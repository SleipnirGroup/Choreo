// Copyright (c) Choreo contributors

#pragma once

#include <coroutine>
#include <exception>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <type_traits>
#include <utility>
#include <variant>

#include "choreo/util/sequential_executor.hpp"

namespace choreo::async {

class CallbackFailure {
 public:
  explicit CallbackFailure(std::exception_ptr error)
      : error_{std::move(error)} {
    if (!error_) {
      throw std::invalid_argument("callback failure requires an exception");
    }
  }

  const std::exception_ptr& Error() const noexcept { return error_; }

 private:
  std::exception_ptr error_;
};

struct CallbackCancelled {};

template <typename T>
using CallbackResult = std::variant<T, CallbackFailure, CallbackCancelled>;

// Cancellation stops waiting; it does not cancel the underlying operation.
// The executor must remain alive and accepting posts until the task is joined.
// Destroy suspended tasks only in the executor context. Completion delivery is
// reserved before the provider starts.
template <typename T>
class CallbackAwaiter {
  static_assert(std::is_nothrow_move_constructible_v<CallbackResult<T>>);

 public:
  using Completion = std::function<void(CallbackResult<T>)>;
  using Register = std::function<void(Completion)>;
  using Resume = std::function<void(std::coroutine_handle<>)>;

  CallbackAwaiter(
      choreo::util::SequentialExecutor& executor, std::stop_token stop,
      Register registration,
      Resume resume =
          [](std::coroutine_handle<> continuation) { continuation.resume(); })
      : executor_{executor},
        stop_{stop},
        registration_{std::move(registration)},
        resume_{std::move(resume)} {
    if (!registration_ || !resume_) {
      throw std::invalid_argument(
          "callback registration or resumption is empty");
    }
  }

  CallbackAwaiter(const CallbackAwaiter&) = delete;
  CallbackAwaiter& operator=(const CallbackAwaiter&) = delete;

  ~CallbackAwaiter() {
    if (state_) {
      if (!executor_.IsCurrent()) {
        std::cerr << "callback awaiter destroyed outside its executor\n";
        std::terminate();
      }
      std::scoped_lock lock{state_->mutex};
      state_->abandoned = true;
    }
  }

  bool await_ready() const noexcept { return false; }

  bool await_suspend(std::coroutine_handle<> continuation) {
    if (!executor_.IsCurrent()) {
      throw std::logic_error("callback awaiter requires its executor context");
    }
    state_ =
        std::make_shared<State>(executor_, continuation, std::move(resume_));
    std::weak_ptr<State> weak = state_;
    state_->delivery = executor_.Reserve([weak] {
      if (auto state = weak.lock()) {
        state->Deliver();
      }
    });
    cancellation_ = std::make_unique<StopCallback>(stop_, [weak] {
      if (auto state = weak.lock()) {
        state->Complete(CallbackCancelled{});
      }
    });
    {
      std::scoped_lock lock{state_->mutex};
      if (state_->result) {
        return false;
      }
    }
    try {
      registration_([weak](CallbackResult<T> result) {
        if (auto state = weak.lock()) {
          state->Complete(std::move(result));
        }
      });
    } catch (...) {
      std::scoped_lock lock{state_->mutex};
      state_->abandoned = true;
      throw;
    }
    std::scoped_lock lock{state_->mutex};
    if (state_->result) {
      return false;
    }
    state_->suspended = true;
    return true;
  }

  CallbackResult<T> await_resume() {
    std::scoped_lock lock{state_->mutex};
    if (!state_->result) {
      throw std::logic_error("callback resumed without a result");
    }
    return std::move(*state_->result);
  }

 private:
  struct State : std::enable_shared_from_this<State> {
    State(choreo::util::SequentialExecutor& executor,
          std::coroutine_handle<> continuation, Resume resume)
        : executor{executor},
          continuation{continuation},
          resume{std::move(resume)} {}

    void Complete(CallbackResult<T> outcome) {
      std::unique_ptr<choreo::util::SequentialExecutor::ReservedTask> delivery;
      {
        std::scoped_lock lock{mutex};
        if (abandoned || result) {
          return;
        }
        result.emplace(std::move(outcome));
        if (!suspended) {
          return;
        }
        delivery = std::move(this->delivery);
      }
      executor.PostReserved(std::move(delivery));
    }

    void Deliver() {
      std::coroutine_handle<> handle;
      {
        std::scoped_lock lock{mutex};
        if (abandoned || delivered) {
          return;
        }
        delivered = true;
        handle = continuation;
      }
      try {
        resume(handle);
      } catch (const std::exception& exception) {
        std::cerr << "cannot resume callback task: " << exception.what()
                  << '\n';
        std::terminate();
      } catch (...) {
        std::cerr << "cannot resume callback task\n";
        std::terminate();
      }
    }

    choreo::util::SequentialExecutor& executor;
    std::coroutine_handle<> continuation;
    Resume resume;
    std::mutex mutex;
    std::optional<CallbackResult<T>> result;
    std::unique_ptr<choreo::util::SequentialExecutor::ReservedTask> delivery;
    bool suspended = false;
    bool abandoned = false;
    bool delivered = false;
  };

  using StopCallback = std::stop_callback<std::function<void()>>;

  choreo::util::SequentialExecutor& executor_;
  std::stop_token stop_;
  Register registration_;
  Resume resume_;
  std::shared_ptr<State> state_;
  std::unique_ptr<StopCallback> cancellation_;
};

}  // namespace choreo::async
