// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <type_traits>
#include <utility>

#include <coro/task.hpp>

#include "choreo/async/callback.hpp"
#include "choreo/util/sequential_executor.hpp"

namespace choreo::async {

class WorkerQueueFull : public std::runtime_error {
 public:
  WorkerQueueFull() : std::runtime_error("worker pool queue is full") {}
};

class WorkerPoolClosed : public std::logic_error {
 public:
  WorkerPoolClosed() : std::logic_error("worker pool is closed") {}
};

// Work owns its inputs and may continue after cancellation of the wait. The
// pool and executor must outlive accepted work and its completion delivery.
// Close rejects new work; Join and destruction drain work off the loop.
class WorkerPool {
 public:
  WorkerPool(std::size_t threads, std::size_t maxPending);
  ~WorkerPool();

  WorkerPool(const WorkerPool&) = delete;
  WorkerPool& operator=(const WorkerPool&) = delete;

  void Close() noexcept;
  void Join();
  // The caller owns completion delivery; uncaught work exceptions are fatal.
  void Post(std::function<void()> work);

  template <typename Work>
  auto Execute(choreo::util::SequentialExecutor& executor, std::stop_token stop,
               Work work)
      -> coro::task<CallbackResult<std::invoke_result_t<Work&>>> {
    using Result = std::invoke_result_t<Work&>;
    using Awaiter = CallbackAwaiter<Result>;
    static_assert(!std::is_void_v<Result>);
    static_assert(std::is_copy_constructible_v<Work>);
    co_return co_await Awaiter{
        executor, stop,
        [this, work = std::move(work)](
            typename Awaiter::Completion completion) mutable {
          Enqueue([work = std::move(work),
                   completion = std::move(completion)]() mutable {
            std::optional<Result> result;
            try {
              result.emplace(std::invoke(work));
            } catch (...) {
              completion(CallbackFailure{std::current_exception()});
              return;
            }
            completion(std::move(*result));
          });
        }};
  }

 private:
  void Enqueue(std::function<void()> work);

  struct Impl;

  const std::size_t maxPending_;
  std::mutex mutex_;
  std::unique_ptr<Impl> impl_;
  std::size_t pending_ = 0;
  bool closed_ = false;
  bool joined_ = false;
};

}  // namespace choreo::async
