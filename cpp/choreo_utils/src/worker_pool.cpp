// Copyright (c) Choreo contributors

#include "choreo/async/worker_pool.hpp"

#include <iostream>
#include <stdexcept>
#include <utility>

#include <asio/post.hpp>
#include <asio/thread_pool.hpp>

namespace choreo::async {
namespace {
thread_local WorkerPool* currentWorker = nullptr;
}

struct WorkerPool::Impl {
  explicit Impl(std::size_t threads) : pool{threads} {}
  asio::thread_pool pool;
};

WorkerPool::WorkerPool(std::size_t threads, std::size_t maxPending)
    : maxPending_{maxPending} {
  if (threads == 0 || maxPending == 0) {
    throw std::invalid_argument("worker pool requires nonzero limits");
  }
  impl_ = std::make_unique<Impl>(threads);
}

WorkerPool::~WorkerPool() {
  Close();
  try {
    Join();
  } catch (...) {
    std::cerr << "worker pool could not join during destruction\n";
    std::terminate();
  }
}

void WorkerPool::Close() noexcept {
  std::lock_guard lock{mutex_};
  closed_ = true;
}

void WorkerPool::Join() {
  if (currentWorker == this) {
    throw std::logic_error("worker cannot join its own pool");
  }
  Close();
  if (!joined_) {
    impl_->pool.join();
    joined_ = true;
  }
}

void WorkerPool::Post(std::function<void()> work) {
  if (!work) {
    throw std::invalid_argument("worker pool work is empty");
  }
  Enqueue(std::move(work));
}

void WorkerPool::Enqueue(std::function<void()> work) {
  std::lock_guard lock{mutex_};
  if (closed_) {
    throw WorkerPoolClosed{};
  }
  if (pending_ >= maxPending_) {
    throw WorkerQueueFull{};
  }
  ++pending_;
  try {
    asio::post(impl_->pool, [this, work = std::move(work)]() mutable {
      {
        std::lock_guard lock{mutex_};
        --pending_;
      }
      auto* previous = std::exchange(currentWorker, this);
      try {
        work();
      } catch (const std::exception& error) {
        std::cerr << "worker completion failed: " << error.what() << '\n';
        std::terminate();
      } catch (...) {
        std::cerr << "worker completion failed\n";
        std::terminate();
      }
      currentWorker = previous;
    });
  } catch (...) {
    --pending_;
    throw;
  }
}

}  // namespace choreo::async
