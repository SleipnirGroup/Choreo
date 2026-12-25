// Copyright (c) Choreo contributors

#include "choreo/document/filesystem_queue.hpp"

#include <algorithm>
#include <atomic>
#include <deque>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

#include "choreo/async/worker_pool.hpp"

namespace choreo::document::filesystem {

struct FilesystemQueue::State : std::enable_shared_from_this<State> {
  struct Operation {
    std::function<void()> start;
    OperationPurpose purpose;
  };
  struct PhaseResult {
    Completion completion;
    std::exception_ptr error;
  };

  explicit State(application::SequentialExecutor& executor)
      : executor{executor}, worker{1, 1} {}

  void RequireExecutorContext() const {
    if (!executor.IsCurrent()) {
      throw std::logic_error("filesystem queue requires its executor context");
    }
  }

  void UpdateBusy() {
    busy.store(projectTransition || active || !operations.empty());
  }

  // Start queued operations in order until one remains active.
  void Advance() {
    RequireExecutorContext();
    if (advancing || finishing) {
      return;
    }
    advancing = true;
    struct Guard {
      bool& value;
      ~Guard() { value = false; }
    } guard{advancing};
    while (!active && !operations.empty()) {
      auto operation = std::move(operations.front());
      operations.pop_front();
      active = true;
      activePurpose = operation.purpose;
      Invoke(std::move(operation.start));
    }
  }

  // Run a start or completion callback. If it starts no phase and retains no
  // owner, finish the operation and deliver its result callbacks in order.
  template <typename Callback>
  void Invoke(Callback&& callback) {
    phaseStarted = false;
    inCallback = true;
    try {
      std::forward<Callback>(callback)();
    } catch (const std::exception& error) {
      std::cerr << "Filesystem operation callback failed: " << error.what()
                << '\n';
    } catch (...) {
      std::cerr << "Filesystem operation callback failed\n";
    }
    inCallback = false;
    if (!phaseStarted && !retained) {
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
      finishing = false;
      retainedOwner.reset();
      UpdateBusy();
    }
  }

  application::SequentialExecutor& executor;
  choreo::async::WorkerPool worker;
  std::deque<Operation> operations;
  bool accepting = true;
  bool active = false;
  bool phaseStarted = false;
  bool retained = false;
  std::shared_ptr<void> retainedOwner;
  bool inCallback = false;
  bool finishing = false;
  bool advancing = false;
  bool projectTransition = false;
  std::vector<std::function<void()>> afterProjectTransition;
  OperationPurpose activePurpose = OperationPurpose::general;
  std::vector<std::function<void()>> afterOperation;
  std::atomic_bool busy{false};
  std::atomic_bool shutdown{false};
  bool workersJoined = false;
};

FilesystemQueue::FilesystemQueue(application::SequentialExecutor& executor)
    : state_{std::make_shared<State>(executor)} {}

FilesystemQueue::~FilesystemQueue() {
  if (!state_->workersJoined) {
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
  state_->UpdateBusy();
  state_->Advance();
}

// Reserve executor delivery, run the phase on the worker, and deliver its
// captured exception before advancing the queue.
void FilesystemQueue::RunPhase(Work work, Completion completion) {
  state_->RequireExecutorContext();
  if (!state_->active || state_->phaseStarted || !work || !completion) {
    throw std::logic_error("invalid filesystem operation phase");
  }
  auto result = std::make_shared<State::PhaseResult>(
      State::PhaseResult{std::move(completion), {}});
  auto delivery = std::make_shared<
      std::unique_ptr<application::SequentialExecutor::ReservedTask>>(
      state_->executor.Reserve([state = state_, result] {
        state->Invoke([&] { result->completion(result->error); });
        state->Advance();
      }));
  state_->worker.Post(
      [state = state_, result, delivery, work = std::move(work)] {
        try {
          work();
        } catch (...) {
          result->error = std::current_exception();
        }
        state->executor.PostReserved(std::move(*delivery));
      });
  state_->phaseStarted = true;
}

void FilesystemQueue::RetainOperation(std::shared_ptr<void> owner) {
  state_->RequireExecutorContext();
  if (!state_->active || !state_->inCallback || state_->retainedOwner ||
      !owner) {
    throw std::logic_error("invalid filesystem operation retention");
  }
  state_->retainedOwner = std::move(owner);
  state_->retained = true;
}

void FilesystemQueue::ReleaseOperation(const std::shared_ptr<void>& owner) {
  state_->RequireExecutorContext();
  if (!state_->active || !state_->inCallback || !state_->retained ||
      state_->phaseStarted || state_->retainedOwner != owner) {
    throw std::logic_error("invalid filesystem operation release");
  }
  state_->retained = false;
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
  return state_->projectTransition || state_->active ||
         !state_->operations.empty();
}

bool FilesystemQueue::HasWaitingNonTransitionWork() const {
  state_->RequireExecutorContext();
  return std::any_of(state_->operations.begin(), state_->operations.end(),
                     [](const State::Operation& operation) {
                       return operation.purpose !=
                              OperationPurpose::project_transition;
                     });
}

bool FilesystemQueue::HasPendingWork() const noexcept {
  return state_->busy.load();
}

bool FilesystemQueue::ProjectTransitionInProgress() const {
  state_->RequireExecutorContext();
  return state_->projectTransition;
}

void FilesystemQueue::BeginProjectTransition() {
  state_->RequireExecutorContext();
  if (state_->projectTransition) {
    throw std::logic_error("project transition is already in progress");
  }
  state_->projectTransition = true;
  state_->UpdateBusy();
}

void FilesystemQueue::EndProjectTransition() {
  state_->RequireExecutorContext();
  if (!state_->projectTransition) {
    throw std::logic_error("no project transition is in progress");
  }
  state_->projectTransition = false;
  auto callbacks = std::move(state_->afterProjectTransition);
  state_->afterProjectTransition.clear();
  for (auto& callback : callbacks) {
    try {
      callback();
    } catch (const std::exception& error) {
      std::cerr << "Project transition callback failed: " << error.what()
                << '\n';
    } catch (...) {
      std::cerr << "Project transition callback failed\n";
    }
  }
  state_->UpdateBusy();
}

void FilesystemQueue::AfterProjectTransition(std::function<void()> callback) {
  state_->RequireExecutorContext();
  if (!callback) {
    throw std::invalid_argument("project transition callback is empty");
  }
  if (state_->projectTransition) {
    state_->afterProjectTransition.push_back(std::move(callback));
  } else {
    callback();
  }
}

bool FilesystemQueue::PreservesTrajectorySet() const {
  state_->RequireExecutorContext();
  return state_->projectTransition ||
         (state_->active &&
          state_->activePurpose != OperationPurpose::general) ||
         std::any_of(state_->operations.begin(), state_->operations.end(),
                     [](const State::Operation& operation) {
                       return operation.purpose != OperationPurpose::general;
                     });
}

bool FilesystemQueue::FreezesChanges() const {
  state_->RequireExecutorContext();
  const auto freezes = [](OperationPurpose purpose) {
    return purpose == OperationPurpose::trajectory_change ||
           purpose == OperationPurpose::history_transition ||
           purpose == OperationPurpose::project_transition;
  };
  return state_->projectTransition ||
         (state_->active && freezes(state_->activePurpose)) ||
         std::any_of(state_->operations.begin(), state_->operations.end(),
                     [&](const State::Operation& operation) {
                       return freezes(operation.purpose);
                     });
}

bool FilesystemQueue::InOperationCallback() const {
  state_->RequireExecutorContext();
  return state_->inCallback;
}

OperationPurpose FilesystemQueue::CurrentPurpose() const {
  state_->RequireExecutorContext();
  return state_->inCallback ? state_->activePurpose : OperationPurpose::general;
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
  state_->worker.Join();
  state_->workersJoined = true;
}

}  // namespace choreo::document::filesystem
