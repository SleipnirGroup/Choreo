// Copyright (c) Choreo contributors

#pragma once

#include <algorithm>
#include <atomic>
#include <deque>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <coro/task.hpp>

#include "choreo/async/callback.hpp"
#include "choreo/async/task_scope.hpp"
#include "choreo/async/worker_pool.hpp"
#include "choreo/document/document_coordinator.hpp"

namespace choreo::document::filesystem {

enum class LogicalFileKind { project, variables, trajectory };

struct LogicalFile {
  application::ProjectToken project;
  LogicalFileKind kind;
  std::string trajectory;

  friend bool operator==(const LogicalFile&, const LogicalFile&) = default;
};

enum class FileOperationResult { completed, superseded };

// All methods except JoinWorkers run on the supplied sequential executor.
// The pool and executor outlive accepted work and completion delivery.
class LogicalFileActors {
 public:
  using Work = std::function<void()>;
  using Completion =
      std::function<void(FileOperationResult, std::exception_ptr)>;
  using ErrorHandler = std::function<void(std::exception_ptr)>;

  LogicalFileActors(application::SequentialExecutor& executor,
                    std::size_t threads, std::size_t maxPending,
                    ErrorHandler onError)
      : executor_{executor},
        pool_{threads, WorkerCapacity(maxPending)},
        maxActive_{maxPending},
        onError_{std::move(onError)},
        scope_{executor, [this](std::exception_ptr error) {
                 onError_(std::move(error));
               }} {
    if (!onError_) {
      throw std::invalid_argument("file actors require an error handler");
    }
  }

  LogicalFileActors(const LogicalFileActors&) = delete;
  LogicalFileActors& operator=(const LogicalFileActors&) = delete;

  // Only consecutive pending autosaves may replace one another. Structural
  // operations always retain their position and receive a completion.
  void Submit(LogicalFile file, bool autosave, Work work,
              Completion completion) {
    RequireContext();
    if (closed_ || !work || !completion ||
        (file.kind == LogicalFileKind::trajectory && file.trajectory.empty()) ||
        (file.kind != LogicalFileKind::trajectory &&
         !file.trajectory.empty())) {
      throw std::invalid_argument("invalid logical file operation");
    }
    RetireOtherProjects(file.project);
    auto actor = FindOrCreate(std::move(file));
    if (actor->failure) {
      std::rethrow_exception(actor->failure);
    }
    auto operation = std::make_shared<Operation>(
        Operation{autosave, std::move(work), std::move(completion)});
    if (autosave && !actor->pending.empty() &&
        actor->pending.back()->autosave) {
      auto superseded = std::exchange(actor->pending.back(), operation);
      Notify(*superseded, FileOperationResult::superseded, {});
    } else {
      actor->pending.push_back(std::move(operation));
    }
    Wake(*actor);
  }

  void Close() {
    RequireContext();
    if (closed_) {
      return;
    }
    closed_ = true;
    for (const auto& actor : actors_) {
      actor->closed = true;
      Wake(*actor);
    }
    scope_.Close();
  }

  void RekeyProject(application::ProjectToken from,
                    application::ProjectToken to) {
    RequireContext();
    if (closed_) {
      throw std::logic_error("cannot rekey closed file actors");
    }
    if (from == to) {
      return;
    }
    for (const auto& actor : actors_) {
      if (actor->file.project != from) {
        continue;
      }
      if (!actor->waiting || !actor->pending.empty() || actor->failure) {
        throw std::logic_error("cannot rekey an active file actor");
      }
      for (const auto& other : actors_) {
        if (other->file.project == to &&
            other->file.kind == actor->file.kind &&
            other->file.trajectory == actor->file.trajectory) {
          throw std::logic_error("file actor identity already exists");
        }
      }
    }
    for (const auto& actor : actors_) {
      if (actor->file.project == from) {
        actor->file.project = to;
      }
    }
  }

  void RetireProject(application::ProjectToken token) {
    RequireContext();
    RetireMatching([&](const Actor& actor) { return actor.file.project == token; });
  }

  void PostWorker(Work work) {
    RequireContext();
    if (closed_) {
      throw std::logic_error("file actors are closed");
    }
    pool_.Post(std::move(work));
  }

  coro::task<void> Join() {
    RequireContext();
    if (!closed_) {
      throw std::logic_error("file actors must be closed before joining");
    }
    co_await scope_.Join();
    joined_.store(true);
  }

  void JoinWorkers() {
    if (executor_.IsCurrent()) {
      throw std::logic_error("file workers must be joined off the executor");
    }
    if (!joined_.load()) {
      throw std::logic_error("file actors must be joined before their workers");
    }
    pool_.Join();
  }

 private:
  static std::size_t WorkerCapacity(std::size_t maxPending) {
    if (maxPending == 0 ||
        maxPending == std::numeric_limits<std::size_t>::max()) {
      throw std::invalid_argument("invalid file worker limit");
    }
    return maxPending + 1;
  }

  struct Operation {
    bool autosave;
    Work work;
    Completion completion;
  };
  using Awaiter = choreo::async::CallbackAwaiter<std::shared_ptr<Operation>>;
  struct Actor {
    explicit Actor(LogicalFile file) : file{std::move(file)} {}
    LogicalFile file;
    std::deque<std::shared_ptr<Operation>> pending;
    Awaiter::Completion waiting;
    std::exception_ptr failure;
    bool executing = false;
    bool closed = false;
  };

  template <typename Predicate>
  void RetireMatching(Predicate matches) {
    for (const auto& actor : actors_) {
      if (matches(*actor) &&
          (actor->executing || !actor->pending.empty())) {
        throw std::logic_error("cannot retire an active file actor");
      }
    }
    std::erase_if(actors_, [&](const auto& actor) {
      if (!matches(*actor)) {
        return false;
      }
      actor->closed = true;
      Wake(*actor);
      return true;
    });
  }

  void RetireOtherProjects(application::ProjectToken token) {
    RetireMatching([&](const Actor& actor) { return actor.file.project != token; });
  }

  void RequireContext() const {
    if (!executor_.IsCurrent()) {
      throw std::logic_error("file actors require their sequential executor");
    }
  }

  std::shared_ptr<Actor> FindOrCreate(LogicalFile file) {
    for (const auto& actor : actors_) {
      if (actor->file == file) {
        return actor;
      }
    }
    auto actor = std::make_shared<Actor>(std::move(file));
    actors_.push_back(actor);
    try {
      scope_.Start(Run(actor));
    } catch (...) {
      actors_.pop_back();
      throw;
    }
    return actor;
  }

  static void Wake(Actor& actor) {
    if (!actor.waiting || (actor.pending.empty() && !actor.closed)) {
      return;
    }
    auto completion = std::exchange(actor.waiting, {});
    std::shared_ptr<Operation> operation;
    if (!actor.pending.empty()) {
      operation = std::move(actor.pending.front());
      actor.pending.pop_front();
      actor.executing = true;
    }
    completion(std::move(operation));
  }

  void Notify(Operation& operation, FileOperationResult result,
              std::exception_ptr error) noexcept {
    try {
      operation.completion(result, std::move(error));
    } catch (...) {
      try {
        onError_(std::current_exception());
      } catch (...) {
        std::terminate();
      }
    }
  }

  using AdmissionAwaiter = choreo::async::CallbackAwaiter<std::monostate>;

  void Acquire(AdmissionAwaiter::Completion completion) {
    if (active_ < maxActive_) {
      ++active_;
      completion(std::monostate{});
    } else {
      admissions_.push_back(std::move(completion));
    }
  }

  void Release() {
    if (admissions_.empty()) {
      --active_;
    } else {
      auto completion = std::move(admissions_.front());
      admissions_.pop_front();
      completion(std::monostate{});
    }
  }

  coro::task<void> Run(std::shared_ptr<Actor> actor) {
    try {
      co_await RunLoop(actor);
    } catch (...) {
      actor->failure = std::current_exception();
      actor->executing = false;
      while (!actor->pending.empty()) {
        auto operation = std::move(actor->pending.front());
        actor->pending.pop_front();
        Notify(*operation, FileOperationResult::completed, actor->failure);
      }
      onError_(actor->failure);
    }
  }

  coro::task<void> RunLoop(std::shared_ptr<Actor> actor) {
    for (;;) {
      auto received = co_await Awaiter{
          executor_, {}, [actor](Awaiter::Completion completion) {
            if (actor->waiting) {
              throw std::logic_error("file actor already has a receiver");
            }
            actor->waiting = std::move(completion);
            Wake(*actor);
          }};
      if (const auto* failure =
              std::get_if<choreo::async::CallbackFailure>(&received)) {
        std::rethrow_exception(failure->Error());
      }
      if (std::holds_alternative<choreo::async::CallbackCancelled>(received)) {
        throw std::logic_error("file actor receive was cancelled");
      }
      auto operation =
          std::get<std::shared_ptr<Operation>>(std::move(received));
      if (!operation) {
        co_return;
      }
      std::exception_ptr error;
      bool admitted = false;
      try {
        auto admission = co_await AdmissionAwaiter{
            executor_, {}, [this](AdmissionAwaiter::Completion completion) {
              Acquire(std::move(completion));
            }};
        if (const auto* failure =
                std::get_if<choreo::async::CallbackFailure>(&admission)) {
          std::rethrow_exception(failure->Error());
        }
        if (std::holds_alternative<choreo::async::CallbackCancelled>(
                admission)) {
          throw std::logic_error("file worker admission was cancelled");
        }
        admitted = true;
        auto result = co_await pool_.Execute(
            executor_, {}, [work = operation->work] {
              work();
              return std::monostate{};
            });
        if (const auto* failure =
                std::get_if<choreo::async::CallbackFailure>(&result)) {
          error = failure->Error();
        } else if (std::holds_alternative<choreo::async::CallbackCancelled>(
                       result)) {
          throw std::logic_error("file actor work was cancelled");
        }
      } catch (...) {
        error = std::current_exception();
      }
      if (admitted) {
        Release();
      }
      actor->executing = false;
      Notify(*operation, FileOperationResult::completed, std::move(error));
    }
  }

  application::SequentialExecutor& executor_;
  choreo::async::WorkerPool pool_;
  const std::size_t maxActive_;
  std::size_t active_ = 0;
  std::deque<AdmissionAwaiter::Completion> admissions_;
  ErrorHandler onError_;
  choreo::async::AsyncTaskScope scope_;
  std::vector<std::shared_ptr<Actor>> actors_;
  bool closed_ = false;
  std::atomic_bool joined_{false};
};

struct FileActorRequest {
  LogicalFile file;
  bool autosave;
  LogicalFileActors::Work work;
};

struct FileActorOutcome {
  FileOperationResult result = FileOperationResult::completed;
  std::exception_ptr error;
};

struct FileActorBatch;
using FileActorBatchAwaiter =
    choreo::async::CallbackAwaiter<std::shared_ptr<FileActorBatch>>;

struct FileActorBatch : std::enable_shared_from_this<FileActorBatch> {
  std::vector<FileActorOutcome> outcomes;
  std::vector<FileActorRequest> requests;
  LogicalFileActors* actors = nullptr;
  std::size_t next = 0;
  std::size_t inFlight = 0;
  std::size_t remaining = 0;
  bool pumping = false;
  FileActorBatchAwaiter::Completion completion;

  void Pump() {
    if (pumping) {
      return;
    }
    pumping = true;
    while (next < requests.size() && inFlight < 1024) {
      const auto i = next++;
      ++inFlight;
      try {
        actors->Submit(
            std::move(requests[i].file), requests[i].autosave,
            std::move(requests[i].work),
            [batch = shared_from_this(), i](FileOperationResult result,
                                             std::exception_ptr error) {
              batch->outcomes[i] = {result, std::move(error)};
              --batch->inFlight;
              --batch->remaining;
              batch->Pump();
            });
      } catch (...) {
        outcomes[i].error = std::current_exception();
        --inFlight;
        --remaining;
      }
    }
    pumping = false;
    if (remaining == 0) {
      completion(shared_from_this());
    }
  }
};

inline std::shared_ptr<FileActorBatch> SubmitFileBatch(
    LogicalFileActors& actors, std::vector<FileActorRequest> requests,
    FileActorBatchAwaiter::Completion completion) {
  auto batch = std::make_shared<FileActorBatch>();
  batch->remaining = requests.size();
  batch->outcomes.resize(requests.size());
  batch->requests = std::move(requests);
  batch->actors = &actors;
  batch->completion = std::move(completion);
  batch->Pump();
  return batch;
}

}  // namespace choreo::document::filesystem
