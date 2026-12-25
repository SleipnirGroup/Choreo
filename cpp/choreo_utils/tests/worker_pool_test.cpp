// Copyright (c) Choreo contributors

#include "choreo/async/worker_pool.hpp"

#include <chrono>
#include <deque>
#include <future>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <variant>

namespace {

using namespace std::chrono_literals;

void Require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

class ManualExecutor final : public choreo::util::SequentialExecutor {
 public:
  void Post(Task task) override {
    std::lock_guard lock{mutex_};
    Append(MakeReservedTask(std::move(task)));
  }

  std::unique_ptr<ReservedTask> Reserve(Task task) override {
    return MakeReservedTask(std::move(task));
  }

  void PostReserved(std::unique_ptr<ReservedTask> task) noexcept override {
    std::lock_guard lock{mutex_};
    Append(std::move(task));
  }

  bool IsCurrent() const noexcept override { return current_ == this; }

  void RunAll() {
    for (;;) {
      Task task;
      {
        std::lock_guard lock{mutex_};
        if (!tasks_) {
          return;
        }
        auto head = std::move(tasks_);
        tasks_ = std::move(head->next);
        if (!tasks_) {
          tail_ = nullptr;
        }
        task = std::move(head->task);
      }
      current_ = this;
      try {
        task();
      } catch (...) {
        current_ = nullptr;
        throw;
      }
      current_ = nullptr;
    }
  }

 private:
  void Append(std::unique_ptr<ReservedTask> task) noexcept {
    auto* next = task.get();
    if (tail_) {
      tail_->next = std::move(task);
    } else {
      tasks_ = std::move(task);
    }
    tail_ = next;
  }

  std::mutex mutex_;
  std::unique_ptr<ReservedTask> tasks_;
  ReservedTask* tail_ = nullptr;
  static thread_local const ManualExecutor* current_;
};

thread_local const ManualExecutor* ManualExecutor::current_ = nullptr;

using Result = choreo::async::CallbackResult<int>;

coro::task<void> RunWork(choreo::async::WorkerPool& pool,
                         ManualExecutor& executor, std::stop_token stop,
                         std::function<int()> work,
                         std::optional<Result>& result,
                         std::exception_ptr& error, bool& onExecutor) {
  try {
    result.emplace(co_await pool.Execute(executor, stop, std::move(work)));
    onExecutor = executor.IsCurrent();
  } catch (...) {
    error = std::current_exception();
  }
}

template <typename Predicate>
void PumpUntil(ManualExecutor& executor, Predicate predicate) {
  for (int attempt = 0; attempt < 3000 && !predicate(); ++attempt) {
    executor.RunAll();
    std::this_thread::sleep_for(1ms);
  }
  executor.RunAll();
  Require(predicate(), "worker test timed out");
}

template <typename Error>
bool IsError(const std::exception_ptr& error) {
  if (!error) {
    return false;
  }
  try {
    std::rethrow_exception(error);
  } catch (const Error&) {
    return true;
  } catch (...) {
    return false;
  }
}

void TestWorkerPool() {
  ManualExecutor executor;
  std::promise<void> started;
  auto startedFuture = started.get_future();
  std::promise<void> release;
  auto gate = release.get_future().share();
  choreo::async::WorkerPool pool{1, 1};
  std::optional<coro::task<void>> task;
  std::optional<Result> result;
  std::exception_ptr error;
  bool onExecutor = false;
  executor.Post([&] {
    task.emplace(RunWork(
        pool, executor, {},
        [&] {
          Require(!executor.IsCurrent(), "work ran on executor");
          return 42;
        },
        result, error, onExecutor));
    task->resume();
  });
  PumpUntil(executor, [&] { return result.has_value(); });
  Require(std::get<int>(*result) == 42 && !error && onExecutor,
          "worker result or executor affinity was wrong");

  std::optional<coro::task<void>> selfJoin;
  std::optional<Result> selfJoinResult;
  std::exception_ptr selfJoinError;
  bool selfJoinOnExecutor = false;
  executor.Post([&] {
    selfJoin.emplace(RunWork(
        pool, executor, {},
        [&] {
          try {
            pool.Join();
          } catch (const std::logic_error&) {
            return 1;
          }
          return 0;
        },
        selfJoinResult, selfJoinError, selfJoinOnExecutor));
    selfJoin->resume();
  });
  PumpUntil(executor, [&] { return selfJoinResult.has_value(); });
  Require(std::get<int>(*selfJoinResult) == 1 && !selfJoinError &&
              selfJoinOnExecutor,
          "worker pool allowed a worker to join itself");

  std::stop_source stop;
  std::optional<coro::task<void>> held;
  std::optional<coro::task<void>> queued;
  std::optional<coro::task<void>> overflow;
  std::optional<coro::task<void>> rejected;
  std::optional<Result> heldResult;
  std::optional<Result> queuedResult;
  std::optional<Result> overflowResult;
  std::optional<Result> rejectedResult;
  std::exception_ptr heldError;
  std::exception_ptr queuedError;
  std::exception_ptr overflowError;
  std::exception_ptr rejectedError;
  bool heldOnExecutor = false;
  bool queuedOnExecutor = false;
  bool overflowOnExecutor = false;
  bool rejectedOnExecutor = false;
  executor.Post([&] {
    held.emplace(RunWork(
        pool, executor, stop.get_token(),
        [&] {
          started.set_value();
          if (gate.wait_for(3s) != std::future_status::ready) {
            throw std::runtime_error("worker gate timed out");
          }
          return 7;
        },
        heldResult, heldError, heldOnExecutor));
    held->resume();
  });
  PumpUntil(executor, [&] {
    return startedFuture.wait_for(0s) == std::future_status::ready;
  });
  executor.Post([&] {
    queued.emplace(RunWork(
        pool, executor, {}, []() -> int { throw std::runtime_error("work"); },
        queuedResult, queuedError, queuedOnExecutor));
    queued->resume();
    overflow.emplace(RunWork(
        pool, executor, {}, [] { return 1; }, overflowResult, overflowError,
        overflowOnExecutor));
    overflow->resume();
  });
  executor.RunAll();
  Require(
      IsError<choreo::async::WorkerQueueFull>(overflowError) && !overflowResult,
      "worker pool accepted work beyond its queue limit");
  stop.request_stop();
  PumpUntil(executor, [&] { return heldResult.has_value(); });
  Require(
      std::holds_alternative<choreo::async::CallbackCancelled>(*heldResult) &&
          heldOnExecutor && !heldError,
      "worker cancellation did not stop waiting on the executor");
  executor.Post([&] { held.reset(); });
  executor.RunAll();
  pool.Close();
  executor.Post([&] {
    rejected.emplace(RunWork(
        pool, executor, {}, [] { return 1; }, rejectedResult, rejectedError,
        rejectedOnExecutor));
    rejected->resume();
  });
  executor.RunAll();
  Require(IsError<choreo::async::WorkerPoolClosed>(rejectedError) &&
              !rejectedResult,
          "closed worker pool accepted work");
  release.set_value();
  pool.Join();
  executor.RunAll();
  Require(queuedResult &&
              std::holds_alternative<choreo::async::CallbackFailure>(
                  *queuedResult) &&
              queuedOnExecutor && !queuedError,
          "accepted worker failure was not delivered on the executor");
  Require(IsError<std::runtime_error>(
              std::get<choreo::async::CallbackFailure>(*queuedResult).Error()),
          "worker failure lost its exception");
}

}  // namespace

int main() {
  try {
    TestWorkerPool();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
