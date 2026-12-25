// Copyright (c) Choreo contributors

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>

namespace choreo::util {

class SequentialExecutor {
 public:
  using Task = std::function<void()>;

  struct ReservedTask {
    ReservedTask(SequentialExecutor* owner, Task task)
        : owner{owner}, task{std::move(task)} {}
    ~ReservedTask() {
      if (reservationCount) {
        --*reservationCount;
      }
    }
    SequentialExecutor* owner;
    Task task;
    std::unique_ptr<ReservedTask> next;
    std::shared_ptr<std::atomic_size_t> reservationCount;
  };

  virtual ~SequentialExecutor() = default;

  // Post is thread-safe, queues tasks without running them inline, and executes
  // them sequentially in submission order. Task exceptions must be reported.
  virtual void Post(Task task) = 0;
  // Reserve before admitting work that must deliver a completion. Committing
  // the reservation is thread-safe, allocation-free, deferred, and FIFO with
  // ordinary posts. The executor must accept work until reservations drain.
  virtual std::unique_ptr<ReservedTask> Reserve(Task task) = 0;
  virtual void PostReserved(std::unique_ptr<ReservedTask> task) noexcept = 0;
  virtual bool IsCurrent() const noexcept = 0;

 protected:
  std::unique_ptr<ReservedTask> MakeReservedTask(Task task) {
    if (!task) {
      throw std::invalid_argument("reserved executor task cannot be empty");
    }
    return std::make_unique<ReservedTask>(this, std::move(task));
  }
};

}  // namespace choreo::util
