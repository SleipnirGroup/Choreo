// Copyright (c) Choreo contributors

#include "choreo/document/filesystem_queue.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <future>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "../logical_file_actors.hpp"
#include "choreo/document/document_coordinator.hpp"

namespace choreo::document::filesystem {

namespace {
constexpr std::size_t kMaxAdmissions = 1024;
}

struct FilesystemQueue::State : std::enable_shared_from_this<State> {
  struct Operation {
    std::function<void()> start;
    OperationPurpose purpose;
    std::set<std::string> affectedTrajectories;
    std::uint64_t sequence;
    bool counted;
  };
  struct FileWork {
    std::function<void(FileCompletion)> fileWork;
    std::shared_ptr<bool> completed;
    LogicalFile file;
    std::uint64_t sequence;
  };
  struct PhaseResult {
    Completion completion;
    std::exception_ptr error;
  };
  explicit State(application::SequentialExecutor& executor)
      : executor{executor}, actorsDrained{actorsStopped.get_future().share()} {}

  void RequireExecutorContext() const {
    if (!executor.IsCurrent()) {
      throw std::logic_error(
          "filesystem queue requires its executor context (the event-loop "
          "thread in the application runtime)");
    }
  }

  void ReleaseAdmission() {
    --admitted;
    while (admitted < kMaxAdmissions && !admissionRetries.empty()) {
      auto retry = std::move(admissionRetries.front());
      admissionRetries.pop_front();
      ++independentCallbacks;
      try {
        retry();
      } catch (const std::exception& error) {
        std::cerr << "Filesystem admission retry failed: " << error.what()
                  << '\n';
      } catch (...) {
        std::cerr << "Filesystem admission retry failed\n";
      }
      --independentCallbacks;
    }
  }

  void Advance() {
    RequireExecutorContext();
    if (advancing || finishing || independentCallbacks != 0) {
      return;
    }
    advancing = true;
    struct AdvanceGuard {
      bool& value;
      ~AdvanceGuard() { value = false; }
    } guard{advancing};
    for (;;) {
      auto nextFile = std::find_if(
          fileWork.begin(), fileWork.end(), [&](const FileWork& next) {
            const auto conflicts = [&](OperationPurpose purpose,
                                       const std::set<std::string>& affected) {
              if (purpose != OperationPurpose::trajectory_change &&
                  purpose != OperationPurpose::history_transition) {
                return true;
              }
              return next.file.kind == LogicalFileKind::trajectory &&
                     affected.contains(next.file.trajectory);
            };
            return !(active &&
                     (inCallback ||
                      conflicts(activePurpose, blockedTrajectories))) &&
                   std::none_of(operations.begin(), operations.end(),
                                [&](const auto& op) {
                                  return op.sequence < next.sequence &&
                                         conflicts(op.purpose,
                                                   op.affectedTrajectories);
                                });
          });
      if (nextFile != fileWork.end()) {
        auto operation = std::move(*nextFile);
        fileWork.erase(nextFile);
        try {
          StartFileWork(operation);
        } catch (const std::exception& error) {
          std::cerr << "Filesystem operation callback failed: " << error.what()
                    << '\n';
        } catch (...) {
          std::cerr
              << "Filesystem operation callback failed with an unknown error\n";
        }
        continue;
      }
      if (active || operations.empty()) {
        return;
      }
      const auto& next = operations.front();
      const bool structural =
          next.purpose == OperationPurpose::trajectory_change ||
          next.purpose == OperationPurpose::history_transition;
      const bool waitingForFiles =
          structural ? std::any_of(runningFiles.begin(), runningFiles.end(),
                                   [&](const auto& file) {
                                     return file.second.kind ==
                                                LogicalFileKind::trajectory &&
                                            next.affectedTrajectories.contains(
                                                file.second.trajectory);
                                   })
                     : independentWork != 0;
      if (waitingForFiles) {
        return;
      }
      active = true;
      auto operation = std::move(operations.front());
      operations.pop_front();
      activePurpose = operation.purpose;
      activeCounted = operation.counted;
      blockedTrajectories = std::move(operation.affectedTrajectories);
      Invoke(std::move(operation.start));
    }
  }

  void StartFileWork(FileWork& operation) {
    auto completed = std::move(operation.completed);
    try {
      runningFiles.emplace_back(completed, std::move(operation.file));
    } catch (...) {
      ReleaseAdmission();
      throw;
    }
    ++independentWork;
    auto state = shared_from_this();
    ++independentCallbacks;
    try {
      operation.fileWork([state, completed](std::function<void()> completion) {
        state->CompleteFileWork(completed, std::move(completion));
      });
    } catch (...) {
      --independentCallbacks;
      if (!std::exchange(*completed, true)) {
        --independentWork;
        std::erase_if(runningFiles, [&](const auto& file) {
          return file.first == completed;
        });
        ReleaseAdmission();
      }
      busy.store(projectTransition || active || !operations.empty() ||
                 !fileWork.empty() || independentWork != 0);
      if (!accepting && !busy.load() && !finishing) {
        CloseActors();
      }
      throw;
    }
    --independentCallbacks;
  }

  void CompleteFileWork(const std::shared_ptr<bool>& completed,
                        std::function<void()> completion) {
    RequireExecutorContext();
    if (!completion || *completed || independentWork == 0) {
      throw std::logic_error("independent file work is already complete");
    }
    *completed = true;
    ++independentCallbacks;
    std::exception_ptr error;
    try {
      completion();
    } catch (...) {
      error = std::current_exception();
    }
    --independentCallbacks;
    --independentWork;
    std::erase_if(runningFiles,
                  [&](const auto& file) { return file.first == completed; });
    ReleaseAdmission();
    busy.store(projectTransition || active || !operations.empty() ||
               !fileWork.empty() || independentWork != 0);
    Advance();
    if (!accepting && !busy.load()) {
      CloseActors();
    }
    if (error) {
      std::rethrow_exception(error);
    }
  }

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
      std::cerr
          << "Filesystem operation callback failed with an unknown error\n";
    }
    inCallback = false;
    if (!phaseStarted && !retained) {
      active = false;
      activePurpose = OperationPurpose::general;
      blockedTrajectories.clear();
      finishing = true;
      if (std::exchange(activeCounted, false)) {
        ReleaseAdmission();
      }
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
      busy.store(projectTransition || !operations.empty() ||
                 !fileWork.empty() || independentWork != 0);
      if (!accepting && !busy.load()) {
        CloseActors();
      }
    }
  }

  static coro::task<void> JoinActors(
      State& state,
      std::unique_ptr<application::SequentialExecutor::ReservedTask> delivery) {
    try {
      co_await state.actors->Join();
    } catch (...) {
      state.actorsError = std::current_exception();
    }
    state.executor.PostReserved(std::move(delivery));
  }

  void CloseActors() {
    if (actorsClosing) {
      return;
    }
    if (!actors) {
      actorsClosing = true;
      actorsStopped.set_value();
      return;
    }
    actors->Close();
    actorsClosing = true;
    actorJoin->resume();
  }

  application::SequentialExecutor& executor;
  std::deque<Operation> operations;
  std::deque<FileWork> fileWork;
  std::vector<std::pair<std::shared_ptr<bool>, LogicalFile>> runningFiles;
  std::uint64_t nextSequence = 0;
  std::size_t admitted = 0;
  std::deque<std::function<void()>> admissionRetries;
  bool accepting = true;
  bool active = false;
  bool activeCounted = false;
  bool phaseStarted = false;
  bool retained = false;
  std::shared_ptr<void> retainedOwner;
  bool inCallback = false;
  bool finishing = false;
  bool advancing = false;
  bool projectTransition = false;
  std::vector<std::function<void()>> afterProjectTransition;
  std::set<std::string> blockedTrajectories;
  std::size_t independentWork = 0;
  std::size_t independentCallbacks = 0;
  OperationPurpose activePurpose = OperationPurpose::general;
  std::vector<std::function<void()>> afterOperation;
  std::atomic_bool busy{false};
  std::atomic_bool shutdown{false};
  std::unique_ptr<LogicalFileActors> actors;
  std::promise<void> actorsStopped;
  std::shared_future<void> actorsDrained;
  std::optional<coro::task<void>> actorJoin;
  std::exception_ptr actorsError;
  bool actorsClosing = false;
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
                              OperationPurpose purpose,
                              std::set<std::string> affectedTrajectories) {
  state_->RequireExecutorContext();
  if (!start || !state_->accepting) {
    throw std::logic_error("filesystem queue is stopped or operation is empty");
  }
  const bool counted = purpose != OperationPurpose::general &&
                       purpose != OperationPurpose::project_transition;
  if (counted && state_->admitted >= kMaxAdmissions) {
    throw FilesystemQueueFull{};
  }
  state_->operations.push_back({std::move(start), purpose,
                                std::move(affectedTrajectories),
                                state_->nextSequence++, counted});
  if (counted) {
    ++state_->admitted;
  }
  state_->busy.store(true);
  state_->Advance();
}

void FilesystemQueue::EnqueueFileWork(
    LogicalFile file, std::function<void(FileCompletion)> start) {
  state_->RequireExecutorContext();
  if (!start || !state_->accepting) {
    throw std::logic_error("filesystem queue is stopped or operation is empty");
  }
  if (state_->admitted >= kMaxAdmissions) {
    throw FilesystemQueueFull{};
  }
  if (state_->runningFiles.capacity() < kMaxAdmissions) {
    state_->runningFiles.reserve(kMaxAdmissions);
  }
  state_->fileWork.push_back({std::move(start), std::make_shared<bool>(false),
                              std::move(file), state_->nextSequence++});
  ++state_->admitted;
  state_->busy.store(true);
  state_->Advance();
}

void FilesystemQueue::WhenAdmissionAvailable(std::function<void()> retry) {
  state_->RequireExecutorContext();
  if (!retry || !state_->accepting) {
    throw std::logic_error("filesystem queue is stopped or retry is empty");
  }
  if (state_->admitted < kMaxAdmissions) {
    throw std::logic_error("filesystem admission is already available");
  }
  state_->admissionRetries.push_back(std::move(retry));
}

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
  FileActors().PostWorker(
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

void FilesystemQueue::ContinueOperation(const std::shared_ptr<void>& owner,
                                        std::function<void()> callback) {
  state_->RequireExecutorContext();
  if (!state_->active || !state_->retained || state_->inCallback ||
      state_->phaseStarted || !callback || state_->retainedOwner != owner) {
    throw std::logic_error("invalid filesystem operation continuation");
  }
  state_->Invoke(std::move(callback));
  state_->Advance();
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
         !state_->operations.empty() || !state_->fileWork.empty() ||
         state_->independentWork != 0;
}

bool FilesystemQueue::HasWaitingNonTransitionWork() const {
  state_->RequireExecutorContext();
  return !state_->fileWork.empty() ||
         std::any_of(state_->operations.begin(), state_->operations.end(),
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
  state_->busy.store(true);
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
  state_->busy.store(state_->projectTransition || state_->active ||
                     !state_->operations.empty() || !state_->fileWork.empty() ||
                     state_->independentWork != 0);
  if (!state_->accepting && !state_->busy.load() && !state_->finishing) {
    state_->CloseActors();
  }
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
                     [&freezes](const State::Operation& operation) {
                       return freezes(operation.purpose);
                     });
}

bool FilesystemQueue::InOperationCallback() const {
  state_->RequireExecutorContext();
  return state_->inCallback || state_->independentCallbacks != 0;
}

OperationPurpose FilesystemQueue::CurrentPurpose() const {
  state_->RequireExecutorContext();
  return state_->inCallback && state_->independentCallbacks == 0
             ? state_->activePurpose
             : OperationPurpose::general;
}

LogicalFileActors& FilesystemQueue::FileActors() {
  state_->RequireExecutorContext();
  if (state_->actorsClosing ||
      (!state_->accepting && !state_->active && state_->independentWork == 0)) {
    throw std::logic_error("filesystem actors are stopping");
  }
  if (!state_->actors) {
    auto delivery = state_->executor.Reserve([state = state_.get()] {
      if (state->actorsError) {
        state->actorsStopped.set_exception(state->actorsError);
      } else {
        state->actorsStopped.set_value();
      }
    });
    auto join = State::JoinActors(*state_, std::move(delivery));
    auto actors = std::make_unique<LogicalFileActors>(
        state_->executor, 4, 1024, [](std::exception_ptr error) {
          try {
            std::rethrow_exception(error);
          } catch (const std::exception& exception) {
            std::cerr << "Filesystem actor failed: " << exception.what()
                      << '\n';
          } catch (...) {
            std::cerr << "Filesystem actor failed\n";
          }
        });
    state_->actorJoin.emplace(std::move(join));
    state_->actors = std::move(actors);
  }
  return *state_->actors;
}

void FilesystemQueue::RetireProjectActors(application::ProjectToken token) {
  state_->RequireExecutorContext();
  if (state_->actors) {
    state_->actors->RetireProject(token);
  }
}

void FilesystemQueue::Shutdown() {
  state_->RequireExecutorContext();
  state_->accepting = false;
  state_->shutdown.store(true);
  if (!state_->projectTransition && !state_->active &&
      state_->operations.empty() && state_->fileWork.empty() &&
      !state_->finishing &&
      state_->independentWork == 0) {
    state_->CloseActors();
  }
}

void FilesystemQueue::WaitForWorker() {
  if (state_->executor.IsCurrent()) {
    throw std::logic_error(
        "filesystem worker must be joined outside the executor context");
  }
  if (!state_->shutdown.load() || state_->busy.load()) {
    throw std::logic_error("filesystem queue must be shut down and idle");
  }
  state_->actorsDrained.get();
  if (state_->actors) {
    state_->actors->JoinWorkers();
  }
  state_->workersJoined = true;
}

}  // namespace choreo::document::filesystem
