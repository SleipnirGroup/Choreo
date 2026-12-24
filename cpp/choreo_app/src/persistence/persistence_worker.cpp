// Copyright (c) Choreo contributors

#include "choreo/document/persistence_worker.hpp"

#include <condition_variable>
#include <deque>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace choreo::document::persistence {

struct PersistenceWorker::Impl {
  struct Work {
    SaveRequest request;
    Completion completion;
  };

  Impl() : thread{[this] { Run(); }}, threadId{thread.get_id()} {}

  void Run() {
    for (;;) {
      Work work;
      {
        std::unique_lock lock{mutex};
        ready.wait(lock, [this] { return stopping || !queue.empty(); });
        if (queue.empty()) {
          return;
        }
        work = std::move(queue.front());
        queue.pop_front();
      }

      SaveCompletion completion{
          std::move(work.request), std::nullopt, std::nullopt, {}};
      try {
        completion.serialized = SerializeDocument(*completion.request.snapshot);
        completion.result =
            SaveRelatedSet(completion.request.files, *completion.serialized,
                           completion.request.saveSet);
      } catch (...) {
        completion.error = std::current_exception();
      }
      try {
        work.completion(std::move(completion));
      } catch (const std::exception& error) {
        std::cerr << "Persistence completion failed: " << error.what() << '\n';
      } catch (...) {
        std::cerr
            << "Persistence completion failed with an unknown exception\n";
      }
    }
  }

  std::mutex mutex;
  std::condition_variable ready;
  std::deque<Work> queue;
  bool stopping = false;
  std::mutex joinMutex;
  std::thread thread;
  const std::thread::id threadId;
};

PersistenceWorker::PersistenceWorker() : impl_{std::make_unique<Impl>()} {}

PersistenceWorker::~PersistenceWorker() {
  try {
    Stop();
  } catch (const std::exception& error) {
    std::cerr << "Cannot stop persistence worker: " << error.what() << '\n';
    std::terminate();
  }
}

void PersistenceWorker::Submit(SaveRequest request, Completion completion) {
  if (!request.snapshot || !completion) {
    throw std::invalid_argument("save requires a snapshot and completion");
  }
  {
    std::lock_guard lock{impl_->mutex};
    if (impl_->stopping) {
      throw std::logic_error("persistence worker is stopped");
    }
    impl_->queue.push_back({std::move(request), std::move(completion)});
  }
  impl_->ready.notify_one();
}

void PersistenceWorker::Stop() {
  if (impl_->threadId == std::this_thread::get_id()) {
    throw std::logic_error("persistence worker cannot join itself");
  }
  std::lock_guard joinLock{impl_->joinMutex};
  {
    std::lock_guard lock{impl_->mutex};
    impl_->stopping = true;
  }
  impl_->ready.notify_one();
  if (impl_->thread.joinable()) {
    impl_->thread.join();
  }
}

}  // namespace choreo::document::persistence
