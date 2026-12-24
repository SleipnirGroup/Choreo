// Copyright (c) Choreo contributors

#include "choreo/document/filesystem_queue.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "choreo/document/document_coordinator.hpp"

namespace choreo::document::filesystem {

struct FilesystemQueue::State : std::enable_shared_from_this<State> {
  struct Operation {
    std::function<void()> start;
    OperationPurpose purpose;
  };
  explicit State(application::SequentialExecutor& executor)
      : executor{executor}, worker{[this] { Run(); }} {}

  ~State() {
    if (worker.joinable()) {
      std::terminate();
    }
  }

  void RequireExecutorContext() const {
    if (!executor.IsCurrent()) {
      throw std::logic_error(
          "filesystem queue requires its executor context (the event-loop "
          "thread in the application runtime)");
    }
  }

  void Advance() {
    RequireExecutorContext();
    if (active || finishing || operations.empty()) {
      return;
    }
    while (!active && !operations.empty()) {
      active = true;
      auto operation = std::move(operations.front());
      operations.pop_front();
      activePurpose = operation.purpose;
      Invoke(std::move(operation.start));
    }
  }

  void Invoke(std::function<void()> callback) {
    phaseStarted = false;
    inCallback = true;
    try {
      callback();
    } catch (const std::exception& error) {
      std::cerr << "Filesystem operation callback failed: " << error.what()
                << '\n';
    } catch (...) {
      std::cerr
          << "Filesystem operation callback failed with an unknown error\n";
    }
    inCallback = false;
    if (!phaseStarted) {
      active = false;
      activePurpose = OperationPurpose::general;
      finishing = true;
      auto callbacks = std::move(afterOperation);
      afterOperation.clear();
      for (auto& callback : callbacks) {
        try {
          callback();
        } catch (const std::exception& error) {
          std::cerr << "Filesystem result callback failed: " << error.what()
                    << '\n';
        } catch (...) {
          std::cerr << "Filesystem result callback failed\n";
        }
      }
      if (finishedCallback) {
        try {
          finishedCallback();
        } catch (const std::exception& error) {
          std::cerr << "Filesystem completion notification failed: "
                    << error.what() << '\n';
        } catch (...) {
          std::cerr << "Filesystem completion notification failed\n";
        }
      }
      finishing = false;
      busy.store(!operations.empty());
    }
  }

  void Run() {
    for (;;) {
      Work work;
      Completion completion;
      {
        std::unique_lock lock{mutex};
        ready.wait(lock, [this] { return stopping || pendingWork; });
        if (!pendingWork) {
          return;
        }
        work = std::move(pendingWork);
        completion = std::move(pendingCompletion);
      }
      std::exception_ptr error;
      try {
        work();
      } catch (...) {
        error = std::current_exception();
      }
      auto state = shared_from_this();
      executor.Post(
          [state, completion = std::move(completion), error]() mutable {
            state->Invoke([&] { completion(error); });
            state->Advance();
          });
    }
  }

  application::SequentialExecutor& executor;
  std::deque<Operation> operations;
  bool accepting = true;
  bool active = false;
  bool phaseStarted = false;
  bool inCallback = false;
  bool finishing = false;
  OperationPurpose activePurpose = OperationPurpose::general;
  std::function<void()> finishedCallback;
  std::vector<std::function<void()>> afterOperation;
  std::atomic_bool busy{false};
  std::atomic_bool shutdown{false};
  std::mutex mutex;
  std::condition_variable ready;
  Work pendingWork;
  Completion pendingCompletion;
  bool stopping = false;
  std::thread worker;
};

FilesystemQueue::FilesystemQueue(application::SequentialExecutor& executor)
    : state_{std::make_shared<State>(executor)} {}

FilesystemQueue::~FilesystemQueue() {
  if (state_->worker.joinable()) {
    std::cerr << "Filesystem queue destroyed before its worker was joined\n";
    std::terminate();
  }
}

void FilesystemQueue::Enqueue(std::function<void()> start,
                              OperationPurpose purpose) {
  state_->RequireExecutorContext();
  if (!start || !state_->accepting) {
    throw std::logic_error("filesystem queue is stopped or operation is empty");
  }
  state_->operations.push_back({std::move(start), purpose});
  state_->busy.store(true);
  state_->Advance();
}

void FilesystemQueue::RunPhase(Work work, Completion completion) {
  state_->RequireExecutorContext();
  if (!state_->active || state_->phaseStarted || !work || !completion) {
    throw std::logic_error("invalid filesystem operation phase");
  }
  {
    std::lock_guard lock{state_->mutex};
    if (state_->stopping || state_->pendingWork) {
      throw std::logic_error("filesystem worker is unavailable");
    }
    state_->pendingWork = std::move(work);
    state_->pendingCompletion = std::move(completion);
    state_->phaseStarted = true;
  }
  state_->ready.notify_one();
}

void FilesystemQueue::InvokeOnExecutor(std::function<void()> callback) {
  state_->RequireExecutorContext();
  if (!state_->active || state_->inCallback || !callback) {
    throw std::logic_error("invalid filesystem executor callback");
  }
  state_->inCallback = true;
  try {
    callback();
    state_->inCallback = false;
  } catch (...) {
    state_->inCallback = false;
    throw;
  }
}

void FilesystemQueue::AfterOperation(std::function<void()> callback) {
  state_->RequireExecutorContext();
  if (!state_->active || !state_->inCallback || !callback) {
    throw std::logic_error("filesystem result requires an active callback");
  }
  state_->afterOperation.push_back(std::move(callback));
}

bool FilesystemQueue::Busy() const {
  state_->RequireExecutorContext();
  return state_->active || !state_->operations.empty();
}

bool FilesystemQueue::HasPendingWork() const noexcept {
  return state_->busy.load();
}

bool FilesystemQueue::PreservesTrajectorySet() const {
  state_->RequireExecutorContext();
  return (state_->active &&
          state_->activePurpose != OperationPurpose::general) ||
         std::any_of(state_->operations.begin(), state_->operations.end(),
                     [](const State::Operation& operation) {
                       return operation.purpose != OperationPurpose::general;
                     });
}

bool FilesystemQueue::FreezesChanges() const {
  state_->RequireExecutorContext();
  return (state_->active &&
          state_->activePurpose == OperationPurpose::history_transition) ||
         std::any_of(state_->operations.begin(), state_->operations.end(),
                     [](const State::Operation& operation) {
                       return operation.purpose ==
                              OperationPurpose::history_transition;
                     });
}

bool FilesystemQueue::InOperationCallback() const {
  state_->RequireExecutorContext();
  return state_->inCallback;
}

OperationPurpose FilesystemQueue::CurrentPurpose() const {
  state_->RequireExecutorContext();
  return state_->activePurpose;
}

void FilesystemQueue::SetFinishedCallback(std::function<void()> callback) {
  state_->RequireExecutorContext();
  if (state_->finishedCallback && callback) {
    throw std::logic_error("filesystem queue already has a coordinator");
  }
  state_->finishedCallback = std::move(callback);
}

void FilesystemQueue::Shutdown() {
  state_->RequireExecutorContext();
  state_->accepting = false;
  state_->shutdown.store(true);
}

void FilesystemQueue::WaitForWorker() {
  if (state_->executor.IsCurrent()) {
    throw std::logic_error(
        "filesystem worker must be joined outside the executor context");
  }
  if (!state_->shutdown.load() || state_->busy.load()) {
    throw std::logic_error("filesystem queue must be shut down and idle");
  }
  {
    std::lock_guard lock{state_->mutex};
    state_->stopping = true;
  }
  state_->ready.notify_one();
  if (state_->worker.joinable()) {
    state_->worker.join();
  }
}

}  // namespace choreo::document::filesystem
