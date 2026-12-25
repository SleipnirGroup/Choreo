// Copyright (c) Choreo contributors

#pragma once

#include <chrono>
#include <exception>
#include <functional>
#include <memory>
#include <stop_token>
#include <variant>

#include <coro/task.hpp>

#include "choreo/async/callback.hpp"
#include "choreo/util/sequential_executor.hpp"

namespace wpi::net {
class EventLoopRunner;
}

namespace choreo::wpi_async {

// Construct off the event loop. The loop must outlive the executor; drain
// accepted work before ShutdownOnLoop(), which rejects and discards queued
// tasks. Destruction may occur on the loop or an external thread, but not from
// one of this executor's own tasks.
class LoopExecutor final : public choreo::util::SequentialExecutor {
 public:
  using ErrorHandler = std::function<void(std::exception_ptr)>;

  explicit LoopExecutor(wpi::net::EventLoopRunner& eventLoop,
                        ErrorHandler errorHandler = {});
  ~LoopExecutor() override;

  LoopExecutor(const LoopExecutor&) = delete;
  LoopExecutor& operator=(const LoopExecutor&) = delete;

  void Post(Task task) override;
  std::unique_ptr<ReservedTask> Reserve(Task task) override;
  void PostReserved(std::unique_ptr<ReservedTask> task) noexcept override;
  bool IsCurrent() const noexcept override;
  // The task and timer must finish or be destroyed on this executor before
  // it shuts down. Cancellation stops the timer and returns CallbackCancelled.
  coro::task<choreo::async::CallbackResult<std::monostate>> Delay(
      std::chrono::milliseconds duration, std::stop_token stop = {});
  void ShutdownOnLoop();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace choreo::wpi_async
