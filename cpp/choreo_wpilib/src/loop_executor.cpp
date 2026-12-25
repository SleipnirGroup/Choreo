// Copyright (c) Choreo contributors

#include "choreo/wpilib/loop_executor.hpp"

#include <cstdint>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

#include "wpi/net/EventLoopRunner.hpp"
#include "wpi/net/uv/Async.hpp"
#include "wpi/net/uv/Timer.hpp"

namespace choreo::wpi_async {
namespace {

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

struct LoopExecutor::Impl {
  Impl(wpi::net::EventLoopRunner& eventLoop, ErrorHandler errorHandler)
      : eventLoop{eventLoop},
        errorHandler{errorHandler ? std::move(errorHandler)
                                  : ErrorHandler{ReportTaskError}} {
    bool initialized = false;
    std::exception_ptr initializationError;
    eventLoop.ExecSync([&](wpi::net::uv::Loop& currentLoop) {
      try {
        loop = currentLoop.shared_from_this();
        async = wpi::net::uv::Async<>::Create(currentLoop);
        if (async) {
          async->wakeup.connect([this] { Drain(); });
          initialized = true;
        }
      } catch (...) {
        initializationError = std::current_exception();
        if (async) {
          async->Close();
          async.reset();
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

  bool IsCurrent() const noexcept {
    return loop && loop->GetThreadId() == std::this_thread::get_id();
  }

  void ShutdownOnLoop() {
    if (!IsCurrent()) {
      throw std::logic_error(
          "event-loop executor shutdown must run on its loop");
    }
    std::shared_ptr<wpi::net::uv::Async<>> oldAsync;
    std::unique_ptr<ReservedTask> discarded;
    {
      std::scoped_lock lock{mutex};
      if (reservations->load() != 0) {
        throw std::logic_error(
            "event-loop executor has outstanding completion reservations");
      }
      accepting = false;
      discarded = std::move(tasks);
      tail = nullptr;
      oldAsync = std::move(async);
    }
    Clear(std::move(discarded));
    if (oldAsync) {
      oldAsync->Close();
    }
  }

  void Drain() {
    std::unique_ptr<ReservedTask> pending;
    {
      std::scoped_lock lock{mutex};
      pending = std::move(tasks);
      tail = nullptr;
    }
    while (pending) {
      bool stillAccepting;
      {
        std::scoped_lock lock{mutex};
        stillAccepting = accepting;
      }
      if (!stillAccepting) {
        Clear(std::move(pending));
        break;
      }
      auto current = std::move(pending);
      pending = std::move(current->next);
      try {
        current->task();
      } catch (...) {
        try {
          errorHandler(std::current_exception());
        } catch (...) {
          ReportTaskError(std::current_exception());
        }
      }
    }
  }

  static void Clear(std::unique_ptr<ReservedTask> pending) noexcept {
    while (pending) {
      auto current = std::move(pending);
      pending = std::move(current->next);
    }
  }

  void Append(std::unique_ptr<ReservedTask> task) noexcept {
    auto* next = task.get();
    if (tail) {
      tail->next = std::move(task);
    } else {
      tasks = std::move(task);
    }
    tail = next;
  }

  wpi::net::EventLoopRunner& eventLoop;
  ErrorHandler errorHandler;
  std::shared_ptr<wpi::net::uv::Loop> loop;
  std::shared_ptr<wpi::net::uv::Async<>> async;
  std::mutex mutex;
  std::unique_ptr<ReservedTask> tasks;
  ReservedTask* tail = nullptr;
  bool accepting = true;
  std::shared_ptr<std::atomic_size_t> reservations =
      std::make_shared<std::atomic_size_t>(0);
};

LoopExecutor::LoopExecutor(wpi::net::EventLoopRunner& eventLoop,
                           ErrorHandler errorHandler)
    : impl_{std::make_unique<Impl>(eventLoop, std::move(errorHandler))} {}

LoopExecutor::~LoopExecutor() {
  if (!impl_->async) {
    return;
  }
  if (IsCurrent()) {
    ShutdownOnLoop();
    return;
  }
  impl_->eventLoop.ExecSync([this](wpi::net::uv::Loop&) { ShutdownOnLoop(); });
}

void LoopExecutor::Post(Task task) {
  auto reserved = MakeReservedTask(std::move(task));
  std::scoped_lock lock{impl_->mutex};
  if (!impl_->accepting || !impl_->async) {
    throw std::logic_error("event-loop executor is stopped");
  }
  impl_->Append(std::move(reserved));
  impl_->async->UnsafeSend();
}

std::unique_ptr<LoopExecutor::ReservedTask> LoopExecutor::Reserve(Task task) {
  auto reserved = MakeReservedTask(std::move(task));
  std::scoped_lock lock{impl_->mutex};
  if (!impl_->accepting || !impl_->async) {
    throw std::logic_error("event-loop executor is stopped");
  }
  ++*impl_->reservations;
  reserved->reservationCount = impl_->reservations;
  return reserved;
}

void LoopExecutor::PostReserved(std::unique_ptr<ReservedTask> task) noexcept {
  std::scoped_lock lock{impl_->mutex};
  if (!task || task->owner != this || !impl_->accepting || !impl_->async) {
    std::cerr << "reserved executor delivery after shutdown\n";
    std::terminate();
  }
  impl_->Append(std::move(task));
  impl_->async->UnsafeSend();
}

bool LoopExecutor::IsCurrent() const noexcept {
  return impl_->IsCurrent();
}

coro::task<choreo::async::CallbackResult<std::monostate>> LoopExecutor::Delay(
    std::chrono::milliseconds duration, std::stop_token stop) {
  if (!IsCurrent()) {
    throw std::logic_error("timer requires its executor context");
  }
  {
    std::scoped_lock lock{impl_->mutex};
    if (!impl_->accepting) {
      throw std::logic_error("event-loop executor is stopped");
    }
  }
  if (duration.count() < 0) {
    throw std::invalid_argument("timer duration cannot be negative");
  }
  struct TimerGuard {
    LoopExecutor& executor;
    std::shared_ptr<wpi::net::uv::Timer> timer;
    ~TimerGuard() {
      if (timer) {
        if (!executor.IsCurrent()) {
          std::cerr << "timer destroyed outside its executor\n";
          std::terminate();
        }
        timer->Close();
      }
    }
  } guard{*this};
  using Awaiter = choreo::async::CallbackAwaiter<std::monostate>;
  co_return co_await Awaiter{
      *this, stop, [this, duration, &guard](Awaiter::Completion completion) {
        guard.timer = wpi::net::uv::Timer::Create(*impl_->loop);
        if (!guard.timer) {
          throw std::runtime_error("failed to create timer");
        }
        guard.timer->timeout.connect(
            [completion] { completion(std::monostate{}); });
        guard.timer->error.connect([completion](wpi::net::uv::Error error) {
          completion(choreo::async::CallbackFailure{
              std::make_exception_ptr(std::runtime_error(error.str()))});
        });
        guard.timer->closed.connect([completion] {
          completion(choreo::async::CallbackFailure{
              std::make_exception_ptr(std::runtime_error("timer closed"))});
        });
        guard.timer->Start(wpi::net::uv::Timer::Time{
            static_cast<std::uint64_t>(duration.count())});
        if (!guard.timer->IsActive()) {
          completion(choreo::async::CallbackFailure{std::make_exception_ptr(
              std::runtime_error("timer did not start"))});
        }
      }};
}

void LoopExecutor::ShutdownOnLoop() {
  impl_->ShutdownOnLoop();
}

}  // namespace choreo::wpi_async
