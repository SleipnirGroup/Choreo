// Copyright (c) Choreo contributors

#include "choreo/document/document_coordinator.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "../src/coroutine_queue.hpp"
#include "../src/logical_file_actors.hpp"
#include "choreo/async/callback.hpp"
#include "choreo/async/task_scope.hpp"
#include "choreo/document/document_workspace.hpp"
#include "choreo/document/evaluation.hpp"
#include "choreo/document/filesystem_queue.hpp"
#include "choreo/document/persistence_service.hpp"
#include "choreo/document/service_operations.hpp"
#include "document_test_fixture.hpp"

namespace {

using namespace choreo::document;
using namespace choreo::document::application;

void Require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

class ManualExecutor final : public SequentialExecutor {
 public:
  ManualExecutor()
      : scope_{*this, [this](std::exception_ptr error) { error_ = error; }} {}

  void Start(coro::task<void> task) { scope_.Start(std::move(task)); }

  void Post(Task task) override {
    std::lock_guard lock{mutex_};
    if (!IsCurrent() && failExternalPosts_) {
      throw std::runtime_error("injected external post failure");
    }
    if (IsCurrent() && executorPostsToFail_ != 0) {
      --executorPostsToFail_;
      throw std::runtime_error("injected executor post failure");
    }
    if (IsCurrent() && executorPostsBeforeFailure_) {
      if (*executorPostsBeforeFailure_ == 0) {
        executorPostsBeforeFailure_.reset();
        throw std::runtime_error("injected executor post failure");
      }
      --*executorPostsBeforeFailure_;
    }
    Append(MakeReservedTask(std::move(task)));
    if (IsCurrent() && failAfterExecutorPost_) {
      failAfterExecutorPost_ = false;
      throw std::runtime_error("injected executor post failure");
    }
  }

  std::unique_ptr<ReservedTask> Reserve(Task task) override {
    std::lock_guard lock{mutex_};
    if (IsCurrent() && reservationsToFail_ != 0) {
      --reservationsToFail_;
      throw std::runtime_error("injected reservation failure");
    }
    if (IsCurrent() && reservationsBeforeFailure_) {
      if (*reservationsBeforeFailure_ == 0) {
        reservationsBeforeFailure_.reset();
        throw std::runtime_error("injected reservation failure");
      }
      --*reservationsBeforeFailure_;
    }
    return MakeReservedTask(std::move(task));
  }

  void PostReserved(std::unique_ptr<ReservedTask> task) noexcept override {
    std::lock_guard lock{mutex_};
    Append(std::move(task));
  }

  bool IsCurrent() const noexcept override { return current_ == this; }

  void FailExecutorPostAfter(std::size_t successfulPosts) {
    Require(IsCurrent(), "post failure must be armed on the executor context");
    executorPostsBeforeFailure_ = successfulPosts;
  }

  void FailNextExecutorPosts(std::size_t count) {
    Require(IsCurrent(), "post failure must be armed on the executor context");
    executorPostsToFail_ = count;
  }

  void FailAfterNextExecutorPost() {
    Require(IsCurrent(), "post failure must be armed on the executor context");
    failAfterExecutorPost_ = true;
  }

  void FailExternalPosts(bool fail) noexcept { failExternalPosts_ = fail; }

  void FailNextReservation() {
    Require(IsCurrent(), "reservation failure must be armed on the executor");
    std::lock_guard lock{mutex_};
    ++reservationsToFail_;
  }

  void FailReservationAfter(std::size_t successfulReservations) {
    Require(IsCurrent(), "reservation failure must be armed on the executor");
    std::lock_guard lock{mutex_};
    reservationsBeforeFailure_ = successfulReservations;
  }

  bool RunOne() {
    Task task;
    {
      std::lock_guard lock{mutex_};
      if (!tasks_) {
        return false;
      }
      auto head = std::move(tasks_);
      tasks_ = std::move(head->next);
      if (!tasks_) {
        tail_ = nullptr;
      }
      task = std::move(head->task);
    }

    const auto previous = current_;
    current_ = this;
    try {
      task();
    } catch (...) {
      current_ = previous;
      throw;
    }
    current_ = previous;
    if (error_) {
      std::rethrow_exception(std::exchange(error_, {}));
    }
    return true;
  }

  void RunAll() {
    while (RunOne()) {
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
  std::optional<std::size_t> executorPostsBeforeFailure_;
  std::size_t executorPostsToFail_ = 0;
  std::size_t reservationsToFail_ = 0;
  std::optional<std::size_t> reservationsBeforeFailure_;
  bool failAfterExecutorPost_ = false;
  std::atomic_bool failExternalPosts_{false};
  std::exception_ptr error_;
  choreo::async::AsyncTaskScope scope_;
  static thread_local const ManualExecutor* current_;
};

thread_local const ManualExecutor* ManualExecutor::current_ = nullptr;

void TestLogicalFileActors() {
  using namespace choreo::document::filesystem;
  using namespace std::chrono_literals;
  ManualExecutor executor;
  std::unique_ptr<LogicalFileActors> actors;
  std::exception_ptr actorError;
  std::vector<std::string> completed;
  std::promise<void> started;
  auto startedFuture = started.get_future();
  std::promise<void> release;
  auto gate = release.get_future().share();
  bool activeRetirementRejected = false;
  const LogicalFile first{{}, LogicalFileKind::trajectory, "first"};
  const LogicalFile second{{}, LogicalFileKind::trajectory, "second"};
  const auto pumpUntil = [&](const auto& predicate) {
    for (int i = 0; i < 3000 && !predicate(); ++i) {
      executor.RunAll();
      std::this_thread::sleep_for(1ms);
    }
    executor.RunAll();
    return predicate();
  };
  const auto completion = [&](std::string name) {
    return [&, name = std::move(name)](FileOperationResult result,
                                       std::exception_ptr error) {
      Require(executor.IsCurrent(), "file completion ran outside executor");
      if (error) {
        completed.push_back(name + ":error");
      } else if (result == FileOperationResult::superseded) {
        completed.push_back(name + ":superseded");
      } else {
        completed.push_back(name);
      }
    };
  };
  executor.Post([&] {
    actors = std::make_unique<LogicalFileActors>(
        executor, 2, 64, [&](std::exception_ptr error) { actorError = error; });
    actors->Submit(
        first, false,
        [&] {
          started.set_value();
          if (gate.wait_for(10s) != std::future_status::ready) {
            throw std::runtime_error("file worker gate timed out");
          }
        },
        completion("first"));
  });
  executor.RunAll();
  Require(pumpUntil([&] {
            return startedFuture.wait_for(0s) == std::future_status::ready;
          }),
          "first file operation did not start");
  executor.Post([&] {
    try {
      actors->RetireProject({});
    } catch (const std::logic_error&) {
      activeRetirementRejected = true;
    }
    actors->Submit(first, true, [] {}, completion("old"));
    actors->Submit(first, true, [] {}, completion("new"));
    actors->Submit(first, false, [] {}, completion("delete"));
    actors->Submit(first, true, [] {}, completion("after-delete"));
    actors->Submit(first, false,
                   [] { throw std::runtime_error("intentional"); },
                   completion("failure"));
    actors->Submit(second, true, [] {}, completion("second"));
  });
  executor.RunAll();
  const bool parallel = pumpUntil([&] {
    return std::find(completed.begin(), completed.end(), "second") !=
           completed.end();
  });
  release.set_value();
  Require(parallel, "unrelated file did not run in parallel");
  Require(pumpUntil([&] { return completed.size() == 7; }),
          "file operations did not drain");
  Require(completed == std::vector<std::string>{
                           "old:superseded", "second", "first", "new",
                           "delete", "after-delete", "failure:error"} &&
              !actorError,
          "file operation ordering, coalescing, or failure was incorrect");
  executor.Post([&] {
    actors->RetireProject({});
    actors->Submit(first, false, [] {}, completion("after-retire"));
  });
  executor.RunAll();
  Require(activeRetirementRejected &&
              pumpUntil([&] { return completed.size() == 8; }) &&
              completed.back() == "after-retire",
          "actor retirement lost or interrupted file work");
  executor.Post([&] {
    actors->Submit(first, false, [] {},
                   [&](FileOperationResult, std::exception_ptr error) {
                     Require(!error, "file work failed before retirement");
                     actors->RetireProject({});
                     actors->Submit(first, false, [] {},
                                    completion("recreated-in-callback"));
                   });
  });
  executor.RunAll();
  Require(pumpUntil([&] { return completed.size() == 9; }) &&
              completed.back() == "recreated-in-callback",
          "actor could not retire during completion");
  std::optional<coro::task<void>> joined;
  executor.Post([&] {
    actors->Close();
    joined.emplace(actors->Join());
    joined->resume();
  });
  executor.RunAll();
  Require(pumpUntil([&] { return joined->is_ready(); }),
          "file actor shutdown did not finish");
  joined->promise().result();
  actors->JoinWorkers();
  executor.Post([&] {
    joined.reset();
    actors.reset();
  });
  executor.RunAll();
}

void TestLogicalFileAdmissionAndClose() {
  using namespace choreo::document::filesystem;
  using namespace std::chrono_literals;
  ManualExecutor executor;
  std::unique_ptr<LogicalFileActors> actors;
  std::optional<coro::task<void>> joined;
  std::exception_ptr actorError;
  std::promise<void> started;
  auto startedFuture = started.get_future();
  std::promise<void> release;
  auto gate = release.get_future().share();
  std::promise<void> prepared;
  auto preparedFuture = prepared.get_future();
  std::vector<std::string> completed;
  bool rejected = false;
  executor.Post([&] {
    actors = std::make_unique<LogicalFileActors>(
        executor, 2, 1, [&](std::exception_ptr error) { actorError = error; });
    actors->Submit(
        {{}, LogicalFileKind::project, {}}, false,
        [&] {
          started.set_value();
          if (gate.wait_for(10s) != std::future_status::ready) {
            throw std::runtime_error("file worker gate timed out");
          }
          throw std::runtime_error("intentional");
        },
        [&](FileOperationResult, std::exception_ptr error) {
          completed.push_back(error ? "failed" : "unexpected");
        });
    actors->Submit(
        {{}, LogicalFileKind::variables, {}}, false, [] {},
        [&](FileOperationResult, std::exception_ptr error) {
          completed.push_back(error ? "unexpected" : "saved");
        });
  });
  executor.RunAll();
  for (int i = 0; i < 3000 &&
                  startedFuture.wait_for(0s) != std::future_status::ready;
       ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(1ms);
  }
  const bool firstStarted =
      startedFuture.wait_for(0s) == std::future_status::ready;
  executor.Post([&] {
    actors->PostWorker([&] { prepared.set_value(); });
    actors->Close();
    try {
      actors->Submit({{}, LogicalFileKind::project, {}}, false, [] {},
                     [](FileOperationResult, std::exception_ptr) {});
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    joined.emplace(actors->Join());
    joined->resume();
  });
  executor.RunAll();
  release.set_value();
  for (int i = 0; i < 3000 && !joined->is_ready(); ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(1ms);
  }
  executor.RunAll();
  Require(firstStarted && joined->is_ready() && rejected && !actorError &&
              preparedFuture.wait_for(0s) == std::future_status::ready &&
              completed == std::vector<std::string>{"failed", "saved"},
          "file admission or close lost accepted work");
  joined->promise().result();
  actors->JoinWorkers();
  executor.Post([&] {
    joined.reset();
    actors.reset();
  });
  executor.RunAll();
}

void TestFileActorBatchAdmissionWindow() {
  using namespace choreo::document::filesystem;
  using namespace std::chrono_literals;
  ManualExecutor executor;
  std::unique_ptr<LogicalFileActors> actors;
  std::shared_ptr<FileActorBatch> batch;
  std::shared_ptr<FileActorBatch> completed;
  std::optional<coro::task<void>> joined;
  std::exception_ptr actorError;
  std::promise<void> release;
  const auto gate = release.get_future().share();
  executor.Post([&] {
    actors = std::make_unique<LogicalFileActors>(
        executor, 2, 64, [&](std::exception_ptr error) { actorError = error; });
    std::vector<FileActorRequest> requests;
    for (std::size_t i = 0; i < 1025; ++i) {
      requests.push_back(
          {{{}, LogicalFileKind::trajectory, std::to_string(i)}, false,
           [gate] { gate.wait(); }});
    }
    batch = SubmitFileBatch(*actors, std::move(requests), [&](auto result) {
      completed = std::get<std::shared_ptr<FileActorBatch>>(std::move(result));
    });
    Require(batch->next == 1024 && batch->inFlight == 1024 && !completed,
            "file batch exceeded its admission window");
  });
  executor.RunAll();
  release.set_value();
  for (int i = 0; i < 3000 && !completed; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(1ms);
  }
  executor.RunAll();
  Require(completed && completed->outcomes.size() == 1025 &&
              std::none_of(completed->outcomes.begin(),
                           completed->outcomes.end(),
                           [](const auto& outcome) { return outcome.error; }) &&
              !actorError,
          "bounded file batch did not drain all accepted requests");
  executor.Post([&] {
    actors->Close();
    joined.emplace(actors->Join());
    joined->resume();
  });
  for (int i = 0; i < 3000 && (!joined || !joined->is_ready()); ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(1ms);
  }
  Require(joined && joined->is_ready(), "file batch actors did not stop");
  joined->promise().result();
  actors->JoinWorkers();
  executor.Post([&] {
    joined.reset();
    batch.reset();
    completed.reset();
    actors.reset();
  });
  executor.RunAll();
}

template <typename Result, typename Callback>
coro::task<void> CaptureWorkspaceResult(coro::task<Result> task,
                                        Callback callback) {
  callback(co_await std::move(task));
}

template <typename Result, typename Callback>
void StartWorkspaceTask(ManualExecutor& executor, coro::task<Result> task,
                        Callback callback) {
  executor.Start(CaptureWorkspaceResult(std::move(task), std::move(callback)));
}

coro::task<void> ServiceWait(
    ManualExecutor& executor,
    choreo::async::CallbackAwaiter<int>::Completion& completion) {
  auto result = co_await choreo::async::CallbackAwaiter<int>{
      executor, {}, [&](auto callback) { completion = std::move(callback); }};
  if (std::get<int>(result) != 42) {
    throw std::runtime_error("unexpected service result");
  }
}

coro::task<void> ServiceImmediate(bool cancel) {
  if (cancel) {
    throw ServiceOperationCancelled{"cancelled"};
  }
  co_return;
}

coro::task<void> ServiceFailure() {
  throw std::runtime_error("expected service failure");
  co_return;
}

void TestServiceOperations() {
  ManualExecutor executor;
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  int errors = 0;
  ServiceOperations operations{coordinator, executor,
                               [&](std::exception_ptr) { ++errors; }, 1};
  choreo::async::CallbackAwaiter<int>::Completion completion;
  std::optional<coro::task<void>> join;
  std::string firstId;
  bool joined = false;
  auto ownedInput = std::make_shared<int>(17);
  std::weak_ptr<int> inputLifetime = ownedInput;
  executor.Post([&] {
    const auto token = std::get<ProjectToken>(coordinator.GetProjectToken());
    executor.FailNextReservation();
    const auto rejected =
        operations.Start(ServiceKind::generation, token,
                         [](std::string) { return ServiceImmediate(false); });
    Require(std::get<ServiceOperationAdmissionError>(rejected).code ==
                ServiceOperationAdmissionErrorCode::status_error,
            "service accepted work without reserving status delivery");
    const auto snapshot = coordinator.SubscribeStatus([](const auto&) {});
    Require(snapshot.initialStatus.statuses.empty(),
            "failed status admission left a running operation");
    Require(std::holds_alternative<std::monostate>(
                coordinator.UnsubscribeStatus(snapshot.id)),
            "could not unsubscribe status snapshot");
    const auto accepted = operations.Start(
        ServiceKind::generation, token,
        [&, ownedInput](std::string) -> coro::task<void> {
          co_await ServiceWait(executor, completion);
          if (*ownedInput != 17) {
            throw std::runtime_error("service input changed during suspension");
          }
        });
    firstId = std::get<AcceptedServiceOperation>(accepted).id;
    const auto overloaded =
        operations.Start(ServiceKind::generation, token,
                         [](std::string) { return ServiceImmediate(false); });
    Require(std::get<ServiceOperationAdmissionError>(overloaded).code ==
                ServiceOperationAdmissionErrorCode::overloaded,
            "service operation limit was not enforced");
  });
  executor.RunAll();
  ownedInput.reset();
  Require(!inputLifetime.expired(),
          "accepted work did not retain its factory inputs");
  completion(42);
  executor.RunAll();
  executor.Post([&] {
    const auto token = std::get<ProjectToken>(coordinator.GetProjectToken());
    const auto immediate =
        operations.Start(ServiceKind::generation, token,
                         [](std::string) { return ServiceImmediate(false); });
    const auto immediateId = std::get<AcceptedServiceOperation>(immediate).id;
    const auto cancelled =
        operations.Start(ServiceKind::generation, token,
                         [](std::string) { return ServiceImmediate(true); });
    const auto cancelledId = std::get<AcceptedServiceOperation>(cancelled).id;
    const auto failed =
        operations.Start(ServiceKind::generation, token,
                         [](std::string) { return ServiceFailure(); });
    const auto failedId = std::get<AcceptedServiceOperation>(failed).id;
    auto snapshot = coordinator.SubscribeStatus([](const auto&) {});
    const auto hasStatus = [&](const std::string& id,
                               ServiceStatusState state) {
      return std::any_of(snapshot.initialStatus.statuses.begin(),
                         snapshot.initialStatus.statuses.end(),
                         [&](const ServiceStatus& status) {
                           return status.operationId == id &&
                                  status.state == state;
                         });
    };
    Require(hasStatus(firstId, ServiceStatusState::succeeded) &&
                hasStatus(immediateId, ServiceStatusState::succeeded) &&
                hasStatus(cancelledId, ServiceStatusState::cancelled) &&
                hasStatus(failedId, ServiceStatusState::failed),
            "status snapshot did not retain terminal service outcomes");
    Require(std::holds_alternative<std::monostate>(
                coordinator.UnsubscribeStatus(snapshot.id)),
            "could not unsubscribe status snapshot");
    Require(std::holds_alternative<ProjectToken>(
                coordinator.AdvanceProjectEpoch(token)),
            "could not advance project token");
    const auto stale =
        operations.Start(ServiceKind::generation, token,
                         [](std::string) { return ServiceImmediate(false); });
    Require(std::get<ServiceOperationAdmissionError>(stale).code ==
                ServiceOperationAdmissionErrorCode::status_error,
            "service accepted work for a stale project");
    operations.Close();
    const auto stopped =
        operations.Start(ServiceKind::generation, token,
                         [](std::string) { return ServiceImmediate(false); });
    Require(std::get<ServiceOperationAdmissionError>(stopped).code ==
                ServiceOperationAdmissionErrorCode::stopped,
            "closed service accepted an operation");
    join.emplace(operations.Join());
    join->resume();
    joined = join->is_ready();
    join->promise().result();
    join.reset();
  });
  executor.RunAll();
  Require(joined && errors == 0,
          "service operation scope did not drain successfully");
}

class QueueFixture {
 public:
  explicit QueueFixture(ManualExecutor& executor)
      : executor_{executor},
        queue{executor},
        gate_{release_.get_future().share()} {}

  void Hold() {
    queue.Enqueue([this] {
      queue.RunPhase([gate = gate_] { gate.wait(); },
                     [this](std::exception_ptr error) {
                       Require(!error, "held filesystem operation failed");
                       completed_ = true;
                     });
    });
  }

  void Release() {
    release_.set_value();
    for (int i = 0; i < 3000 && !completed_; ++i) {
      executor_.RunAll();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    executor_.RunAll();
    Require(completed_, "held filesystem operation did not complete");
  }

  ~QueueFixture() {
    executor_.Post([&] { queue.Shutdown(); });
    bool busy = true;
    for (int i = 0; i < 3000 && busy; ++i) {
      executor_.RunAll();
      executor_.Post([&] { busy = queue.Busy(); });
      executor_.RunAll();
      if (busy) {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
      }
    }
    queue.WaitForWorker();
  }

  ManualExecutor& executor_;
  filesystem::FilesystemQueue queue;
  std::promise<void> release_;
  std::shared_future<void> gate_;
  bool completed_ = false;
};

void TestFileWorkLifecycleBarrier() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  std::vector<std::string> events;
  filesystem::FilesystemQueue::FileCompletion first;
  filesystem::FilesystemQueue::FileCompletion second;
  filesystem::FilesystemQueue::FileCompletion after;
  executor.Post([&] {
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::project, {}}, [&](auto completion) {
          first = std::move(completion);
          events.emplace_back("first");
        });
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::variables, {}}, [&](auto completion) {
          second = std::move(completion);
          events.emplace_back("second");
        });
    filesystem.queue.Enqueue([&] { events.emplace_back("barrier"); });
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::project, {}}, [&](auto completion) {
          after = std::move(completion);
          events.emplace_back("after");
        });
    Require(events == std::vector<std::string>{"first", "second"},
            "independent file work was serialized or crossed the barrier");
    first([&] {
      Require(filesystem.queue.InOperationCallback(),
              "file completion lacked its coordinator context");
      events.emplace_back("first-done");
    });
    bool duplicateRejected = false;
    try {
      first([] {});
    } catch (const std::logic_error&) {
      duplicateRejected = true;
    }
    Require(duplicateRejected && filesystem.queue.Busy(),
            "duplicate file completion consumed another operation");
    Require(events.back() == "first-done",
            "lifecycle barrier started before all files finished");
    second([&] { events.emplace_back("second-done"); });
    Require(
        events == std::vector<std::string>{"first", "second", "first-done",
                                           "second-done", "barrier", "after"},
        "file work did not resume after its lifecycle barrier");
    after([&] { events.emplace_back("after-done"); });
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::project, {}}, [](auto completion) {
          completion(
              [] { throw std::runtime_error("injected completion failure"); });
        });
    Require(!filesystem.queue.Busy(),
            "a failing synchronous completion corrupted file work accounting");
  });
  executor.RunAll();
}

void TestFilesystemAdmissionLimit() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  std::size_t completed = 0;
  bool fileRejected = false;
  bool intentRejected = false;
  bool retried = false;
  executor.Post([&] {
    filesystem.Hold();
    for (std::size_t i = 0; i < 1024; ++i) {
      filesystem.queue.EnqueueFileWork(
          {{}, filesystem::LogicalFileKind::project, {}}, [&](auto finish) {
            finish([&] { ++completed; });
          });
    }
    try {
      filesystem.queue.EnqueueFileWork(
          {{}, filesystem::LogicalFileKind::project, {}}, [](auto) {});
    } catch (const filesystem::FilesystemQueueFull&) {
      fileRejected = true;
    }
    try {
      filesystem.queue.Enqueue([] {},
                               filesystem::OperationPurpose::trajectory_change);
    } catch (const filesystem::FilesystemQueueFull&) {
      intentRejected = true;
    }
    filesystem.queue.WhenAdmissionAvailable([&] {
      retried = true;
      filesystem.queue.EnqueueFileWork(
          {{}, filesystem::LogicalFileKind::project, {}}, [&](auto finish) {
            finish([&] { ++completed; });
          });
    });
  });
  executor.RunAll();
  Require(fileRejected && intentRejected && !retried && completed == 0,
          "filesystem admission did not reject at the limit");
  filesystem.Release();
  Require(retried && completed == 1025,
          "filesystem admission did not drain and retry accepted work");
}

void TestWorkspaceAllowsUnrelatedFileWork() {
  using namespace std::chrono_literals;
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  std::promise<void> release;
  auto gate = release.get_future().share();
  std::vector<std::string> events;
  filesystem::FilesystemQueue::FileCompletion blocked;
  filesystem::FilesystemQueue::FileCompletion project;
  filesystem::FilesystemQueue::FileCompletion other;
  filesystem::FilesystemQueue::FileCompletion after;
  executor.Post([&] {
    filesystem.queue.Enqueue(
        [&] {
          filesystem.queue.RunPhase([gate] { gate.wait(); },
                                    [&](std::exception_ptr error) {
                                      Require(!error, "workspace phase failed");
                                      events.emplace_back("workspace-done");
                                    });
        },
        filesystem::OperationPurpose::trajectory_change, {"blocked"});
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::trajectory, "blocked"},
        [&](auto completion) {
          blocked = std::move(completion);
          events.emplace_back("blocked");
        });
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::project, {}}, [&](auto completion) {
          Require(filesystem.queue.InOperationCallback() &&
                      filesystem.queue.CurrentPurpose() ==
                          filesystem::OperationPurpose::general,
                  "independent file work inherited workspace authority");
          project = std::move(completion);
          events.emplace_back("project");
        });
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::trajectory, "other"},
        [&](auto completion) {
          other = std::move(completion);
          events.emplace_back("other");
        });
    filesystem.queue.Enqueue([&] { events.emplace_back("barrier"); });
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::variables, {}}, [&](auto completion) {
          after = std::move(completion);
          events.emplace_back("after");
        });
    Require(events == std::vector<std::string>{"project", "other"},
            "workspace did not admit only unrelated work before the barrier");
    other([] {});
    Require(!blocked && !after,
            "workspace allowed conflicting work or crossed a barrier");
  });
  executor.RunAll();
  release.set_value();
  for (int i = 0; i < 3000 && !blocked; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(1ms);
  }
  executor.RunAll();
  Require(blocked &&
              events == std::vector<std::string>{"project", "other",
                                                 "workspace-done", "blocked"},
          "conflicting file work did not wait for workspace completion");
  executor.Post([&] {
    blocked([] {});
    Require(!after && events.back() == "blocked",
            "workspace barrier overtook concurrent file work");
    project([] {});
    Require(
        after && events == std::vector<std::string>{"project", "other",
                                                    "workspace-done", "blocked",
                                                    "barrier", "after"},
        "later file work crossed the workspace barrier");
    after([] {});
  });
  executor.RunAll();
}

void TestStructuralIntentsAndFileAdmission() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  std::vector<std::string> events;
  filesystem::FilesystemQueue::FileCompletion first;
  filesystem::FilesystemQueue::FileCompletion project;
  filesystem::FilesystemQueue::FileCompletion unrelated;
  filesystem::FilesystemQueue::FileCompletion later;
  filesystem::FilesystemQueue::FileCompletion after;
  executor.Post([&] {
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::trajectory, "changed"},
        [&](auto completion) {
          first = std::move(completion);
          events.emplace_back("first");
        });
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::project, {}}, [&](auto completion) {
          project = std::move(completion);
          events.emplace_back("project");
        });
    filesystem.queue.Enqueue([&] { events.emplace_back("structural-1"); },
                             filesystem::OperationPurpose::trajectory_change,
                             {"changed"});
    filesystem.queue.Enqueue([&] { events.emplace_back("structural-2"); },
                             filesystem::OperationPurpose::history_transition,
                             {"another"});
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::trajectory, "changed"},
        [&](auto completion) {
          later = std::move(completion);
          events.emplace_back("later");
        });
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::trajectory, "unrelated"},
        [&](auto completion) {
          unrelated = std::move(completion);
          events.emplace_back("unrelated");
        });
    filesystem.queue.Enqueue([&] { events.emplace_back("barrier"); });
    filesystem.queue.EnqueueFileWork(
        {{}, filesystem::LogicalFileKind::variables, {}}, [&](auto completion) {
          after = std::move(completion);
          events.emplace_back("after");
        });
    Require(events == std::vector<std::string>{"first", "project", "unrelated"},
            "queued structural work blocked unrelated file admission");
    first([&] { events.emplace_back("first-done"); });
    Require(events == std::vector<std::string>{"first", "project", "unrelated",
                                               "first-done", "structural-1",
                                               "later", "structural-2"},
            "structural intents did not respect conflicting file order");
    Require(!after, "lifecycle barrier overtook accepted file work");
    later([] {});
    project([] {});
    Require(!after, "lifecycle barrier did not wait for unrelated file work");
    unrelated([] {});
    Require(after && events[events.size() - 2] == "barrier" &&
                events.back() == "after",
            "lifecycle barrier did not drain before admitting later work");
    after([] {});
  });
  executor.RunAll();
}

struct ScopeEvent {
  std::coroutine_handle<> continuation;

  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> handle) noexcept {
    continuation = handle;
  }
  void await_resume() const noexcept {}
  void Complete() { std::exchange(continuation, {}).resume(); }
};

coro::task<void> ScopeWait(ScopeEvent& event, int& completed, bool fail) {
  co_await event;
  if (fail) {
    throw std::runtime_error{"injected scoped task failure"};
  }
  ++completed;
}

coro::task<void> ScopeJoin(choreo::async::AsyncTaskScope& scope, bool& joined) {
  co_await scope.Join();
  joined = true;
}

coro::task<void> ScopeCompleteInline(int& completed) {
  ++completed;
  co_return;
}

coro::task<void> ScopeStartNested(choreo::async::AsyncTaskScope& scope,
                                  int& completed) {
  scope.Start(ScopeCompleteInline(completed));
  ++completed;
  co_return;
}

void TestAsyncTaskScope() {
  using choreo::async::AsyncTaskScope;
  ManualExecutor executor;
  ScopeEvent first;
  ScopeEvent second;
  int completed = 0;
  int errors = 0;
  bool joined = false;
  bool rejected = false;
  std::optional<coro::task<void>> join;
  AsyncTaskScope scope{
      executor, [&](std::exception_ptr error) {
        try {
          std::rethrow_exception(error);
        } catch (const std::runtime_error& exception) {
          if (std::string{exception.what()} == "injected scoped task failure") {
            ++errors;
          }
        }
      }};
  executor.Post([&] {
    scope.Start(ScopeStartNested(scope, completed));
    Require(completed == 2, "nested inline task did not complete");
    scope.Start(ScopeWait(first, completed, true));
    scope.Start(ScopeWait(second, completed, false));
    scope.Close(true);
    Require(scope.StopToken().stop_requested(),
            "task scope did not request cancellation");
    try {
      scope.Start(ScopeWait(first, completed, false));
    } catch (const std::logic_error&) {
      rejected = true;
    }
    join.emplace(ScopeJoin(scope, joined));
    join->resume();
  });
  executor.RunAll();
  executor.Post([&] { first.Complete(); });
  executor.RunAll();
  Require(rejected && errors == 1 && !joined,
          "task scope lost an error or joined before all tasks completed");
  executor.Post([&] { second.Complete(); });
  executor.RunAll();
  Require(joined && completed == 3 && join->is_ready(),
          "task scope did not join completed tasks");
  join->promise().result();
}

void TestAbandonedScopeJoin() {
  ManualExecutor executor;
  ScopeEvent event;
  int completed = 0;
  bool abandonedJoined = false;
  bool joined = false;
  std::optional<coro::task<void>> join;
  choreo::async::AsyncTaskScope scope{executor, [](std::exception_ptr error) {
                                        std::rethrow_exception(error);
                                      }};
  executor.Post([&] {
    scope.Start(ScopeWait(event, completed, false));
    scope.Close();
    auto abandoned = ScopeJoin(scope, abandonedJoined);
    abandoned.resume();
  });
  executor.RunAll();
  executor.Post([&] {
    event.Complete();
    join.emplace(ScopeJoin(scope, joined));
    join->resume();
  });
  executor.RunAll();
  Require(completed == 1 && !abandonedJoined && joined,
          "abandoned scope join left a dangling waiter");
  join->promise().result();
}

coro::task<void> DispatchScopedTask(ManualExecutor& executor,
                                    std::vector<std::string>& events) {
  events.emplace_back("before");
  co_await choreo::async::ExecutorDispatch{executor};
  Require(executor.IsCurrent(), "dispatched task resumed off the executor");
  events.emplace_back("after");
}

coro::task<void> FailScopedDispatch(ManualExecutor& executor,
                                    bool afterEnqueue) {
  if (afterEnqueue) {
    executor.FailAfterNextExecutorPost();
  } else {
    executor.FailNextExecutorPosts(2);
  }
  co_await choreo::async::ExecutorDispatch{executor};
  throw std::runtime_error("failed post resumed task");
}

void TestScopedExecutorDispatch() {
  ManualExecutor executor;
  std::vector<std::string> events;
  bool joined = false;
  int errors = 0;
  std::optional<coro::task<void>> join;
  choreo::async::AsyncTaskScope scope{
      executor, [&](std::exception_ptr error) {
        try {
          std::rethrow_exception(error);
        } catch (const std::runtime_error& exception) {
          if (std::string{exception.what()} ==
              "injected executor post failure") {
            ++errors;
          }
        }
      }};
  executor.Post([&] {
    scope.Start(DispatchScopedTask(executor, events));
    scope.Start(FailScopedDispatch(executor, false));
    scope.Start(FailScopedDispatch(executor, true));
    events.emplace_back("started");
    scope.Close();
    join.emplace(ScopeJoin(scope, joined));
    join->resume();
    Require(!joined, "scope joined before dispatched continuation ran");
  });
  executor.RunAll();
  Require(joined && errors == 2 &&
              events == std::vector<std::string>{"before", "started", "after"},
          "scoped executor dispatch lost deferral or post failure");
  join->promise().result();
}

void TestExecutorDispatchAbandonedTask() {
  ManualExecutor executor;
  std::vector<std::string> events;
  executor.Post([&] {
    auto task = DispatchScopedTask(executor, events);
    task.resume();
  });
  executor.RunAll();
  Require(events == std::vector<std::string>{"before"},
          "executor dispatch resumed an abandoned task");
}

using IntCallback = choreo::async::CallbackAwaiter<int>;

coro::task<void> AwaitIntCallback(ManualExecutor& executor,
                                  std::stop_token stop,
                                  IntCallback::Register registration,
                                  std::vector<int>& values,
                                  int& cancellations) {
  auto result = co_await IntCallback{executor, stop, std::move(registration)};
  Require(executor.IsCurrent(), "callback resumed off the executor");
  if (const auto* value = std::get_if<int>(&result)) {
    values.push_back(*value);
  } else if (const auto* error =
                 std::get_if<choreo::async::CallbackFailure>(&result)) {
    std::rethrow_exception(error->Error());
  } else {
    ++cancellations;
  }
}

void TestCallbackAwaiterInlineAndRegistrationFailure() {
  ManualExecutor executor;
  std::vector<int> values;
  int cancellations = 0;
  int errors = 0;
  bool joined = false;
  std::optional<coro::task<void>> join;
  choreo::async::AsyncTaskScope scope{
      executor, [&](std::exception_ptr error) {
        try {
          std::rethrow_exception(error);
        } catch (const std::runtime_error& exception) {
          if (std::string{exception.what()} == "registration failed" ||
              std::string{exception.what()} == "callback failed") {
            ++errors;
          }
        }
      }};
  executor.Post([&] {
    scope.Start(AwaitIntCallback(
        executor, scope.StopToken(),
        [](auto complete) {
          complete(7);
          complete(8);
        },
        values, cancellations));
    scope.Start(AwaitIntCallback(
        executor, scope.StopToken(),
        [](auto complete) {
          complete(9);
          throw std::runtime_error("registration failed");
        },
        values, cancellations));
    scope.Start(AwaitIntCallback(
        executor, scope.StopToken(),
        [](auto complete) {
          complete(choreo::async::CallbackFailure{
              std::make_exception_ptr(std::runtime_error("callback failed"))});
        },
        values, cancellations));
    scope.Close();
    join.emplace(ScopeJoin(scope, joined));
    join->resume();
  });
  executor.RunAll();
  Require(joined && values == std::vector<int>{7} && cancellations == 0 &&
              errors == 2,
          "inline callback or registration failure was not handled once");
  join->promise().result();
}

void TestCallbackAwaiterCancellationAndRaces() {
  for (int iteration = 0; iteration < 25; ++iteration) {
    ManualExecutor executor;
    std::vector<int> values;
    int cancellations = 0;
    int errors = 0;
    bool joined = false;
    IntCallback::Completion completion;
    std::optional<coro::task<void>> join;
    choreo::async::AsyncTaskScope scope{executor,
                                        [&](std::exception_ptr) { ++errors; }};
    executor.Post([&] {
      scope.Start(AwaitIntCallback(
          executor, scope.StopToken(),
          [&](auto callback) { completion = std::move(callback); }, values,
          cancellations));
    });
    executor.RunAll();
    Require(static_cast<bool>(completion), "callback was not registered");
    std::promise<void> release;
    auto gate = release.get_future().share();
    std::thread first{[&] {
      gate.wait();
      completion(1);
    }};
    std::thread second{[&] {
      gate.wait();
      completion(2);
    }};
    executor.Post([&] {
      scope.Close(true);
      join.emplace(ScopeJoin(scope, joined));
      join->resume();
    });
    release.set_value();
    executor.RunAll();
    first.join();
    second.join();
    executor.RunAll();
    completion(3);
    executor.RunAll();
    Require(joined && errors == 0 &&
                values.size() + static_cast<std::size_t>(cancellations) == 1,
            "callback cancellation race did not resolve exactly once");
    join->promise().result();
  }

  ManualExecutor executor;
  std::vector<int> values;
  int cancellations = 0;
  bool registered = false;
  std::stop_source stop;
  stop.request_stop();
  choreo::async::AsyncTaskScope scope{executor, [](std::exception_ptr error) {
                                        std::rethrow_exception(error);
                                      }};
  executor.Post([&] {
    scope.Start(AwaitIntCallback(
        executor, stop.get_token(), [&](auto) { registered = true; }, values,
        cancellations));
    scope.Close();
  });
  executor.RunAll();
  Require(!registered && values.empty() && cancellations == 1,
          "already-cancelled task registered a callback");
}

void TestCallbackAwaiterAbandonedTask() {
  ManualExecutor executor;
  std::vector<int> values;
  int cancellations = 0;
  IntCallback::Completion completion;
  std::optional<coro::task<void>> task;
  executor.Post([&] {
    task.emplace(AwaitIntCallback(
        executor, {}, [&](auto callback) { completion = std::move(callback); },
        values, cancellations));
    task->resume();
  });
  executor.RunAll();
  Require(static_cast<bool>(completion), "callback was not registered");
  executor.Post([&] { task.reset(); });
  std::thread worker{[&] { completion(5); }};
  worker.join();
  executor.RunAll();
  completion(6);
  executor.RunAll();
  Require(values.empty() && cancellations == 0,
          "callback resumed an abandoned coroutine");
}

void TestCallbackAwaiterReservedDelivery() {
  for (bool afterEnqueue : {false, true}) {
    ManualExecutor executor;
    std::vector<int> values;
    int cancellations = 0;
    int errors = 0;
    bool joined = false;
    IntCallback::Completion completion;
    std::optional<coro::task<void>> join;
    choreo::async::AsyncTaskScope scope{executor,
                                        [&](std::exception_ptr) { ++errors; }};
    executor.Post([&] {
      scope.Start(AwaitIntCallback(
          executor, scope.StopToken(),
          [&](auto callback) { completion = std::move(callback); }, values,
          cancellations));
      if (afterEnqueue) {
        executor.FailAfterNextExecutorPost();
      } else {
        executor.FailNextExecutorPosts(1);
      }
      completion(5);
      scope.Close();
      join.emplace(ScopeJoin(scope, joined));
      join->resume();
    });
    executor.RunAll();
    Require(joined && errors == 0 && values == std::vector<int>{5} &&
                cancellations == 0,
            "reserved callback delivery failed when ordinary posts failed");
    join->promise().result();
  }
}

void TestCallbackReservationFailure() {
  ManualExecutor executor;
  std::vector<int> values;
  int cancellations = 0;
  bool providerStarted = false;
  bool reported = false;
  bool joined = false;
  std::optional<coro::task<void>> join;
  choreo::async::AsyncTaskScope scope{executor, [&](std::exception_ptr error) {
                                        try {
                                          std::rethrow_exception(error);
                                        } catch (const std::runtime_error&) {
                                          reported = true;
                                        }
                                      }};
  executor.Post([&] {
    executor.FailNextReservation();
    scope.Start(AwaitIntCallback(
        executor, scope.StopToken(), [&](auto) { providerStarted = true; },
        values, cancellations));
    scope.Close();
    join.emplace(ScopeJoin(scope, joined));
    join->resume();
  });
  executor.RunAll();
  Require(reported && joined && !providerStarted && values.empty(),
          "reservation failure admitted callback work");
  join->promise().result();
}

coro::task<void> RunNestedCoroutine(
    filesystem::detail::CoroutineOperation& operation, ManualExecutor& executor,
    std::vector<std::string>& events, std::atomic_bool& workerOffExecutor) {
  const auto error = co_await operation.OnWorker(
      [&] { workerOffExecutor.store(!executor.IsCurrent()); });
  if (error) {
    std::rethrow_exception(error);
  }
  Require(executor.IsCurrent(), "nested coroutine resumed off the executor");
  events.emplace_back("nested");
}

coro::task<void> RunQueueCoroutine(
    filesystem::detail::CoroutineOperation& operation, ManualExecutor& executor,
    std::vector<std::string>& events, std::atomic_bool& workerOffExecutor) {
  events.emplace_back("start");
  co_await RunNestedCoroutine(operation, executor, events, workerOffExecutor);
  Require(executor.IsCurrent(), "parent coroutine resumed off the executor");
  events.emplace_back("resumed");
  const auto error = co_await operation.OnWorker(
      [] { throw std::runtime_error("injected coroutine worker failure"); });
  if (error) {
    std::rethrow_exception(error);
  }
}

void TestCoroutineQueueLifecycle() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  std::vector<std::string> events;
  std::atomic_bool workerOffExecutor{false};
  bool errorReported = false;
  bool done = false;
  executor.Post([&] {
    filesystem::detail::CoroutineOperation::Enqueue(
        filesystem.queue, executor, filesystem::OperationPurpose::general,
        [&](auto& operation) {
          return RunQueueCoroutine(operation, executor, events,
                                   workerOffExecutor);
        },
        [&](std::exception_ptr error) {
          try {
            std::rethrow_exception(error);
          } catch (const std::runtime_error& exception) {
            errorReported = std::string{exception.what()} ==
                            "injected coroutine worker failure";
          }
          events.emplace_back("error");
        });
    filesystem.queue.Enqueue([&] {
      events.emplace_back("next");
      done = true;
    });
  });
  executor.RunAll();
  for (int i = 0; i < 3000 && !done; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  Require(done && workerOffExecutor.load() && errorReported &&
              events == std::vector<std::string>{"start", "nested", "resumed",
                                                 "error", "next"},
          "coroutine queue lost ordering, executor affinity, or an error");
}

coro::task<void> RunDeferredQueueCoroutine(
    filesystem::detail::CoroutineOperation& operation,
    filesystem::FilesystemQueue& queue, std::vector<std::string>& events) {
  events.emplace_back("start");
  co_await operation.Defer();
  Require(queue.InOperationCallback() &&
              queue.CurrentPurpose() ==
                  filesystem::OperationPurpose::history_transition,
          "deferred continuation lost operation context");
  events.emplace_back("first");
  const auto error = co_await operation.OnWorker([] {});
  if (error) {
    std::rethrow_exception(error);
  }
  events.emplace_back("worker");
  co_await operation.Defer();
  Require(queue.InOperationCallback(),
          "second deferred continuation lost operation context");
  events.emplace_back("second");
}

void TestCoroutineQueueDeferredOrdering() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  std::vector<std::string> events;
  bool done = false;
  bool foreignContinuationRejected = false;
  bool newOperationRejected = false;
  executor.Post([&] {
    filesystem::detail::CoroutineOperation::Enqueue(
        filesystem.queue, executor,
        filesystem::OperationPurpose::history_transition,
        [&](auto& operation) {
          return RunDeferredQueueCoroutine(operation, filesystem.queue, events);
        },
        [](std::exception_ptr error) { std::rethrow_exception(error); });
    filesystem.queue.Enqueue([&] {
      events.emplace_back("next");
      done = true;
    });
    executor.Post([&] {
      Require(filesystem.queue.Busy() && filesystem.queue.FreezesChanges() &&
                  !filesystem.queue.InOperationCallback(),
              "suspended operation lost queue ownership or leaked context");
      try {
        filesystem.queue.ContinueOperation(std::make_shared<int>(0), [] {});
      } catch (const std::logic_error&) {
        foreignContinuationRejected = true;
      }
      filesystem.queue.Shutdown();
      try {
        filesystem.queue.Enqueue([] {});
      } catch (const std::logic_error&) {
        newOperationRejected = true;
      }
      events.emplace_back("observer");
    });
  });
  executor.RunAll();
  for (int i = 0; i < 3000 && !done; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  Require(done && foreignContinuationRejected && newOperationRejected &&
              events == std::vector<std::string>{"start", "first", "observer",
                                                 "worker", "second", "next"},
          "deferred coroutine did not retain whole-operation ordering");
}

coro::task<void> FailDeferredQueueCoroutine(
    filesystem::detail::CoroutineOperation& operation,
    ManualExecutor& executor) {
  executor.FailNextExecutorPosts(1);
  co_await operation.Defer();
  throw std::runtime_error("failed post resumed coroutine");
}

void TestCoroutineQueueDeferredPostFailure() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  bool errorReported = false;
  bool nextStarted = false;
  executor.Post([&] {
    filesystem::detail::CoroutineOperation::Enqueue(
        filesystem.queue, executor, filesystem::OperationPurpose::general,
        [&](auto& operation) {
          return FailDeferredQueueCoroutine(operation, executor);
        },
        [&](std::exception_ptr error) {
          try {
            std::rethrow_exception(error);
          } catch (const std::runtime_error& exception) {
            errorReported = std::string{exception.what()} ==
                            "injected executor post failure";
          }
        });
    filesystem.queue.Enqueue([&] { nextStarted = true; });
  });
  executor.RunAll();
  Require(errorReported && nextStarted,
          "failed deferred post did not release and report the operation");
}

coro::task<void> RunCallbackQueueCoroutine(
    filesystem::detail::CoroutineOperation& operation,
    filesystem::FilesystemQueue& queue, std::stop_token stop,
    IntCallback::Completion& completion, std::vector<std::string>& events) {
  auto result = co_await operation.OnCallback<int>(
      stop, [&](auto callback) { completion = std::move(callback); });
  Require(queue.InOperationCallback() && queue.FreezesChanges(),
          "callback did not restore its filesystem operation context");
  if (const auto* value = std::get_if<int>(&result)) {
    events.push_back("value:" + std::to_string(*value));
  } else if (std::holds_alternative<choreo::async::CallbackCancelled>(result)) {
    events.emplace_back("cancelled");
  } else {
    std::rethrow_exception(
        std::get<choreo::async::CallbackFailure>(result).Error());
  }
}

void TestCoroutineQueueCallbackOrdering() {
  for (bool cancel : {false, true}) {
    ManualExecutor executor;
    QueueFixture filesystem{executor};
    std::stop_source stop;
    IntCallback::Completion completion;
    std::vector<std::string> events;
    executor.Post([&] {
      filesystem::detail::CoroutineOperation::Enqueue(
          filesystem.queue, executor,
          filesystem::OperationPurpose::history_transition,
          [&](auto& operation) {
            return RunCallbackQueueCoroutine(operation, filesystem.queue,
                                             stop.get_token(), completion,
                                             events);
          },
          [](std::exception_ptr error) { std::rethrow_exception(error); });
      filesystem.queue.Enqueue([&] { events.emplace_back("next"); });
    });
    executor.RunAll();
    Require(completion && filesystem.queue.HasPendingWork() && events.empty(),
            "callback suspension did not retain the filesystem operation");
    if (cancel) {
      stop.request_stop();
    } else {
      std::thread worker{[&] {
        completion(42);
        completion(43);
      }};
      worker.join();
    }
    executor.RunAll();
    completion(44);
    executor.RunAll();
    Require(events == (cancel ? std::vector<std::string>{"cancelled", "next"}
                              : std::vector<std::string>{"value:42", "next"}),
            "callback did not preserve filesystem operation ordering");
  }
}

void TestFilesystemQueueRetainedOwner() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  std::weak_ptr<int> weakOwner;
  bool nextStarted = false;
  executor.Post([&] {
    filesystem.queue.Enqueue([&] {
      auto owner = std::make_shared<int>(42);
      weakOwner = owner;
      filesystem.queue.RetainOperation(owner);
    });
    filesystem.queue.Enqueue([&] { nextStarted = true; });
  });
  executor.RunAll();
  Require(
      !weakOwner.expired() && !nextStarted && filesystem.queue.HasPendingWork(),
      "queue did not retain the suspended operation owner");
  executor.Post([&] {
    auto owner = weakOwner.lock();
    Require(static_cast<bool>(owner), "retained operation owner expired");
    filesystem.queue.ContinueOperation(
        owner, [&] { filesystem.queue.ReleaseOperation(owner); });
  });
  executor.RunAll();
  Require(
      nextStarted && weakOwner.expired() && !filesystem.queue.HasPendingWork(),
      "queue did not release its owner after operation completion");
}

void TestFilesystemQueuePhases() {
  ManualExecutor executor;
  filesystem::FilesystemQueue queue{executor};
  std::vector<std::string> events;
  std::mutex mutex;
  std::promise<void> releaseFirstWork;
  auto firstWorkGate = releaseFirstWork.get_future().share();
  const auto record = [&](std::string event) {
    std::lock_guard lock{mutex};
    events.push_back(std::move(event));
  };
  bool finished = false;
  executor.Post([&] {
    queue.Enqueue(
        [&] {
          record("first-start");
          queue.RunPhase(
              [&] {
                record("first-work");
                firstWorkGate.wait();
                throw std::runtime_error{"expected"};
              },
              [&](std::exception_ptr error) {
                Require(static_cast<bool>(error), "worker error was lost");
                record("first-complete");
                queue.RunPhase([&] { record("rollback"); },
                               [&](std::exception_ptr rollbackError) {
                                 Require(!rollbackError, "rollback failed");
                                 record("rollback-complete");
                                 queue.AfterOperation([&] {
                                   Require(
                                       !queue.FreezesChanges(),
                                       "history restriction outlived result");
                                   record("first-result");
                                 });
                               });
              });
        },
        filesystem::OperationPurpose::history_transition);
    queue.Enqueue([&] {
      record("second-start");
      queue.RunPhase([&] { record("second-work"); },
                     [&](std::exception_ptr error) {
                       Require(!error, "second worker phase failed");
                       record("second-complete");
                       finished = true;
                     });
    });
    Require(queue.Busy(), "queue was not busy with outstanding operations");
    queue.Shutdown();
  });
  executor.RunAll();
  bool earlyJoinRejected = false;
  try {
    queue.WaitForWorker();
  } catch (const std::logic_error&) {
    earlyJoinRejected = true;
  }
  releaseFirstWork.set_value();
  for (int i = 0; i < 3000 && !finished; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  queue.WaitForWorker();
  Require(earlyJoinRejected && finished,
          "queue did not drain before its worker joined");
  Require(events == std::vector<std::string>{"first-start", "first-work",
                                             "first-complete", "rollback",
                                             "rollback-complete",
                                             "first-result", "second-start",
                                             "second-work", "second-complete"},
          "filesystem operations or rollback phases ran out of order");
}

void TestFilesystemReservedCompletion() {
  ManualExecutor executor;
  filesystem::FilesystemQueue queue{executor};
  std::promise<void> release;
  auto gate = release.get_future().share();
  bool completed = false;
  executor.Post([&] {
    queue.Enqueue([&] {
      queue.RunPhase([gate] { gate.wait(); },
                     [&](std::exception_ptr error) {
                       Require(!error && executor.IsCurrent(),
                               "reserved filesystem completion failed");
                       completed = true;
                       executor.FailExternalPosts(false);
                       queue.Shutdown();
                     });
    });
    executor.FailExternalPosts(true);
  });
  executor.RunAll();
  bool ordinaryPostFailed = false;
  try {
    executor.Post([] {});
  } catch (const std::runtime_error&) {
    ordinaryPostFailed = true;
  }
  release.set_value();
  for (int i = 0; i < 3000 && !completed; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  Require(ordinaryPostFailed && completed,
          "filesystem completion depended on ordinary executor posts");
  queue.WaitForWorker();
}

template <typename T>
bool HasError(const OperationResult<T>& result, CoordinatorErrorCode code) {
  const auto* error = std::get_if<CoordinatorError>(&result);
  return error && error->code == code;
}

void TestConcurrentRevisionGuard() {
  ManualExecutor executor;
  auto initial = MakeTestDocument();
  DocumentCoordinator coordinator{initial, executor};
  std::optional<OperationResult<DocumentView>> firstResult;
  std::optional<OperationResult<DocumentView>> secondResult;

  auto first = static_cast<DocumentContent>(initial);
  first.project.name = "First";
  auto second = static_cast<DocumentContent>(initial);
  second.project.name = "Second";

  std::thread firstRequest([&] {
    executor.Post(
        [&] { firstResult = coordinator.Commit(std::move(first), 0); });
  });
  std::thread secondRequest([&] {
    executor.Post(
        [&] { secondResult = coordinator.Commit(std::move(second), 0); });
  });
  firstRequest.join();
  secondRequest.join();

  Require(!firstResult && !secondResult,
          "executor ran a request inline instead of enqueueing it");
  executor.RunAll();
  Require(firstResult && secondResult,
          "concurrent requests did not both receive a result");

  const bool firstWon = std::holds_alternative<DocumentView>(*firstResult);
  const auto& success = firstWon ? *firstResult : *secondResult;
  const auto& stale = firstWon ? *secondResult : *firstResult;
  const auto* view = std::get_if<DocumentView>(&success);
  Require(view && view->revision == 1 &&
              view->snapshot->project.name != "Test" &&
              HasError(stale, CoordinatorErrorCode::stale_revision),
          "serialized edits did not preserve the revision guard");
}

void TestConsistentViewsAndOrderedNotifications() {
  ManualExecutor executor;
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::optional<DocumentSubscription> subscription;
  std::optional<DocumentSubscription> lateSubscription;
  std::vector<DocumentEvent> events;
  std::vector<DocumentEvent> lateEvents;
  executor.Post([&] {
    subscription = coordinator.Subscribe(
        [&](const DocumentEvent& event) { events.push_back(event); });
  });

  auto first = static_cast<DocumentContent>(MakeTestDocument());
  first.project.name = "One";
  auto second = first;
  second.project.name = "Two";
  std::optional<OperationResult<DocumentView>> firstCommit;
  std::optional<OperationResult<DocumentView>> secondCommit;
  executor.Post([&] { firstCommit = coordinator.Commit(std::move(first), 0); });
  executor.Post([&] {
    lateSubscription = coordinator.Subscribe(
        [&](const DocumentEvent& event) { lateEvents.push_back(event); });
  });
  executor.Post(
      [&] { secondCommit = coordinator.Commit(std::move(second), 1); });

  Require(!subscription && events.empty(),
          "executor ran a request inline instead of enqueueing it");
  executor.RunAll();
  Require(subscription && subscription->initialView.revision == 0 &&
              subscription->initialView.snapshot->project.name == "Test",
          "subscription did not provide its consistent initial view");
  Require(lateSubscription && lateSubscription->initialView.revision == 1,
          "late subscription did not capture its initial revision");
  Require(firstCommit && secondCommit &&
              std::get<DocumentView>(*firstCommit).revision == 1 &&
              std::get<DocumentView>(*secondCommit).revision == 2,
          "commit result snapshot and revision were inconsistent");
  Require(events.size() == 2 && events[0].sequence == 1 &&
              events[0].revision == 1 &&
              events[0].snapshot->project.name == "One" &&
              events[1].sequence == 2 && events[1].revision == 2 &&
              events[1].snapshot->project.name == "Two",
          "document notifications were not delivered in publication order");
  Require(lateEvents.size() == 1 && lateEvents.front().revision == 2,
          "subscription received an event older than its initial view");
}

void TestShutdownRejectsQueuedNotifications() {
  ManualExecutor executor;
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::vector<DocumentEvent> events;
  std::vector<ServiceStatusEvent> statusEvents;
  std::optional<DocumentSubscription> subscription;
  std::optional<ServiceStatusSubscription> statusSubscription;
  std::optional<ProjectToken> projectToken;
  executor.Post([&] {
    projectToken = std::get<DocumentView>(coordinator.GetView()).projectToken;
    subscription = coordinator.Subscribe(
        [&](const DocumentEvent& event) { events.push_back(event); });
    statusSubscription =
        coordinator.SubscribeStatus([&](const ServiceStatusEvent& event) {
          statusEvents.push_back(event);
        });
  });
  executor.RunAll();
  Require(subscription.has_value() && statusSubscription.has_value(),
          "subscription setup failed");

  auto changed = static_cast<DocumentContent>(MakeTestDocument());
  changed.project.name = "Changed";
  std::optional<OperationResult<DocumentView>> commitResult;
  std::optional<OperationResult<std::monostate>> shutdownResult;
  std::optional<OperationResult<std::monostate>> statusResult;
  executor.Post([&] {
    commitResult = coordinator.Commit(std::move(changed), 0);
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    statusResult = coordinator.PublishStatus(
        {ServiceKind::persistence, "save-1", ServiceStatusState::running,
         std::nullopt, "saving"},
        token);
    shutdownResult = coordinator.Shutdown();
  });
  executor.RunAll();
  Require(commitResult && std::holds_alternative<DocumentView>(*commitResult) &&
              statusResult &&
              std::holds_alternative<std::monostate>(*statusResult) &&
              shutdownResult &&
              std::holds_alternative<std::monostate>(*shutdownResult) &&
              events.empty() && statusEvents.empty(),
          "shutdown did not suppress a queued late notification");

  std::optional<OperationResult<DocumentView>> stoppedResult;
  std::optional<OperationResult<DocumentView>> lateGeneration;
  std::optional<OperationResult<std::monostate>> lateStatus;
  executor.Post([&] {
    stoppedResult = coordinator.GetView();
    lateGeneration =
        coordinator.CommitGeneratedTrajectory(Trajectory{}, *projectToken);
    lateStatus =
        coordinator.PublishStatus({ServiceKind::generation, "late-job",
                                   ServiceStatusState::succeeded, 1.0, "late"},
                                  *projectToken);
  });
  executor.RunAll();
  Require(stoppedResult && HasError(*stoppedResult,
                                    CoordinatorErrorCode::coordinator_stopped),
          "coordinator accepted work after shutdown");
  Require(lateGeneration &&
              HasError(*lateGeneration,
                       CoordinatorErrorCode::coordinator_stopped) &&
              lateStatus &&
              HasError(*lateStatus, CoordinatorErrorCode::coordinator_stopped),
          "coordinator accepted late service completions after shutdown");
}

void TestUndoRedoViews() {
  ManualExecutor executor;
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  auto changed = static_cast<DocumentContent>(MakeTestDocument());
  changed.project.name = "Changed";
  std::optional<OperationResult<DocumentView>> commitResult;
  std::optional<OperationResult<DocumentView>> undoResult;
  std::optional<OperationResult<DocumentView>> redoResult;
  executor.Post(
      [&] { commitResult = coordinator.Commit(std::move(changed), 0); });
  executor.Post([&] { undoResult = coordinator.Undo(); });
  executor.Post([&] { redoResult = coordinator.Redo(); });

  executor.RunAll();
  const auto* committed =
      commitResult ? std::get_if<DocumentView>(&*commitResult) : nullptr;
  const auto* undone =
      undoResult ? std::get_if<DocumentView>(&*undoResult) : nullptr;
  const auto* redone =
      redoResult ? std::get_if<DocumentView>(&*redoResult) : nullptr;
  Require(committed && committed->revision == 1 && committed->canUndo &&
              undone && undone->revision == 2 &&
              undone->snapshot->project.name == "Test" && !undone->canUndo &&
              undone->canRedo && redone && redone->revision == 3 &&
              redone->snapshot->project.name == "Changed" && redone->canUndo &&
              !redone->canRedo,
          "undo/redo did not return coherent document views");
}

void TestExecutorContextRequired() {
  ManualExecutor executor;
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  bool rejected = false;
  try {
    static_cast<void>(coordinator.GetView());
  } catch (const std::logic_error&) {
    rejected = true;
  }
  Require(rejected, "coordinator allowed access outside its executor context");
}

void TestProjectTokenRejectsStaleResults() {
  ManualExecutor executor;
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::optional<ProjectToken> oldToken;
  std::optional<ProjectToken> currentToken;
  std::optional<OperationResult<DocumentView>> staleGeneration;
  std::optional<OperationResult<std::monostate>> staleStatus;

  executor.Post([&] {
    const auto initial = coordinator.GetView();
    oldToken = std::get<DocumentView>(initial).projectToken;
    const auto advanced = coordinator.AdvanceProjectEpoch(*oldToken);
    currentToken = std::get<ProjectToken>(advanced);
    staleGeneration =
        coordinator.CommitGeneratedTrajectory(Trajectory{}, *oldToken);
    staleStatus =
        coordinator.PublishStatus({ServiceKind::generation, "old-job",
                                   ServiceStatusState::running, 0.5, "solving"},
                                  *oldToken);
  });
  executor.RunAll();

  Require(oldToken && currentToken && *oldToken != *currentToken,
          "project lifetime advancement did not change its token");
  Require(staleGeneration &&
              HasError(*staleGeneration, CoordinatorErrorCode::stale_project),
          "generation result from an earlier project lifetime was accepted");
  Require(staleStatus &&
              HasError(*staleStatus, CoordinatorErrorCode::stale_project),
          "status from an earlier project lifetime was accepted");

  std::optional<OperationResult<DocumentView>>
      currentGeneration;
  executor.Post([&] {
    currentGeneration =
        coordinator.CommitGeneratedTrajectory(Trajectory{}, *currentToken);
  });
  executor.RunAll();
  Require(currentGeneration && !HasError(*currentGeneration,
                                         CoordinatorErrorCode::stale_project),
          "current project token was rejected");
}

void TestStatusSequenceAndSubscriptionSnapshot() {
  ManualExecutor executor;
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::optional<ServiceStatusSubscription> subscription;
  std::vector<ServiceStatusEvent> events;
  std::optional<OperationResult<std::monostate>> firstPublish;
  std::optional<OperationResult<std::monostate>> secondPublish;
  std::optional<OperationResult<ProjectToken>> advancedToken;
  std::optional<OperationResult<std::monostate>> stalePublish;
  std::optional<ProjectToken> originalToken;
  std::optional<std::uint64_t> documentRevision;
  std::optional<ServiceStatusSnapshot> currentStatus;
  std::optional<ServiceStatusSnapshot> resetStatus;

  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    originalToken = token;
    firstPublish =
        coordinator.PublishStatus({ServiceKind::generation, "job-1",
                                   ServiceStatusState::running, 0.2, "solving"},
                                  token);
    subscription = coordinator.SubscribeStatus(
        [&](const ServiceStatusEvent& event) { events.push_back(event); });
    secondPublish =
        coordinator.PublishStatus({ServiceKind::generation, "job-1",
                                   ServiceStatusState::running, 0.4, "solving"},
                                  token);
    currentStatus = coordinator.GetStatusSnapshot();
    advancedToken = coordinator.AdvanceProjectEpoch(token);
    resetStatus = coordinator.GetStatusSnapshot();
    stalePublish = coordinator.PublishStatus(
        {ServiceKind::generation, "job-1", ServiceStatusState::succeeded, 1.0,
         "complete"},
        token);
  });
  executor.RunAll();

  Require(firstPublish &&
              std::holds_alternative<std::monostate>(*firstPublish) &&
              secondPublish &&
              std::holds_alternative<std::monostate>(*secondPublish),
          "coordinator rejected valid status updates");
  Require(subscription && subscription->initialStatus.sequence == 1 &&
              subscription->initialStatus.statuses.size() == 1 &&
              subscription->initialStatus.statuses.front().progress == 0.2,
          "status subscription did not provide its consistent initial state");
  Require(originalToken && currentStatus && currentStatus->sequence == 2 &&
              currentStatus->projectToken == *originalToken &&
              currentStatus->statuses.size() == 1 &&
              currentStatus->statuses.front().progress == 0.4 && resetStatus &&
              resetStatus->sequence == 3 && resetStatus->statuses.empty() &&
              resetStatus->projectToken != *originalToken,
          "status snapshots did not reflect the latest state and reset");
  Require(
      originalToken && events.size() == 3 && events[0].sequence == 1 &&
          events[1].sequence == 2 &&
          events[1].kind == ServiceStatusEvent::Kind::updated &&
          events[1].status && events[1].status->progress == 0.4 &&
          events[1].projectToken == *originalToken && events[2].sequence == 3 &&
          events[2].kind == ServiceStatusEvent::Kind::reset &&
          !events[2].status && events[2].projectToken != events[1].projectToken,
      "status hints did not reflect queued updates and the epoch change");
  Require(advancedToken &&
              std::holds_alternative<ProjectToken>(*advancedToken) &&
              stalePublish &&
              HasError(*stalePublish, CoordinatorErrorCode::stale_project),
          "project epoch change did not invalidate prior status publishers");

  std::optional<OperationResult<std::monostate>> invalidProgress;
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    const auto token = view.projectToken;
    documentRevision = view.revision;
    invalidProgress =
        coordinator.PublishStatus({ServiceKind::generation, "job-2",
                                   ServiceStatusState::running, 1.5, "invalid"},
                                  token);
  });
  executor.RunAll();
  Require(invalidProgress &&
              HasError(*invalidProgress, CoordinatorErrorCode::invalid_status),
          "coordinator accepted status progress outside the valid range");
  Require(documentRevision == 0,
          "status publication changed the document revision");
}

void TestProjectLifecycleAdvancesToken() {
  ManualExecutor executor;
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::optional<ProjectToken> initialToken;
  std::optional<OperationResult<ProjectToken>> closeResult;
  std::optional<OperationResult<DocumentView>> closedView;
  std::optional<OperationResult<DocumentView>> closedEdit;
  executor.Post([&] {
    initialToken = std::get<DocumentView>(coordinator.GetView()).projectToken;
    closeResult = coordinator.CloseProject(*initialToken);
    closedView = coordinator.GetView();
    closedEdit =
        coordinator.Commit(static_cast<DocumentContent>(MakeTestDocument()), 0);
  });
  executor.RunAll();

  Require(initialToken && closeResult &&
              std::holds_alternative<ProjectToken>(*closeResult) &&
              std::get<ProjectToken>(*closeResult) != *initialToken,
          "closing a project did not advance its token");
  Require(closedView &&
              HasError(*closedView, CoordinatorErrorCode::project_closed) &&
              closedEdit &&
              HasError(*closedEdit, CoordinatorErrorCode::project_closed),
          "closed project still accepted document operations");

  auto reopenedDocument = static_cast<DocumentContent>(MakeTestDocument());
  reopenedDocument.project.name = "Reopened";
  session::DocumentStore reopenedStore{reopenedDocument};
  auto reopenedFiles =
      persistence::SerializeDocument(*reopenedStore.Snapshot());
  std::optional<OperationResult<DocumentView>> openResult;
  executor.Post([&] {
    openResult = coordinator.OpenProject(reopenedDocument, reopenedFiles,
                                         std::get<ProjectToken>(*closeResult));
  });
  executor.RunAll();
  const auto* opened =
      openResult ? std::get_if<DocumentView>(&*openResult) : nullptr;
  Require(
      opened && opened->projectToken != std::get<ProjectToken>(*closeResult),
      "opening a project did not advance its token");
  Require(opened->snapshot->project.name == "Reopened",
          "opening a project did not publish its document");
  Require(!opened->dirty.project && !opened->dirty.variables,
          "opening a project did not reset its saved baseline");

  auto replacementDocument = static_cast<DocumentContent>(MakeTestDocument());
  replacementDocument.project.name = "Replacement";
  session::DocumentStore replacementStore{replacementDocument};
  auto replacementFiles =
      persistence::SerializeDocument(*replacementStore.Snapshot());
  std::optional<OperationResult<DocumentView>> replaceResult;
  executor.Post([&] {
    replaceResult = coordinator.ReplaceProject(
        replacementDocument, replacementFiles, opened->projectToken);
  });
  executor.RunAll();
  const auto* replaced =
      replaceResult ? std::get_if<DocumentView>(&*replaceResult) : nullptr;
  Require(replaced && replaced->projectToken != opened->projectToken &&
              replaced->snapshot->project.name == "Replacement",
          "replacing a project did not advance its token");
}

void TestSaveCompletionGuards() {
  ManualExecutor executor;
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::optional<OperationResult<DocumentView>> saved;
  std::optional<OperationResult<DocumentView>> stale;
  executor.Post([&] {
    const auto initial = std::get<DocumentView>(coordinator.GetView());
    const auto serialized = persistence::SerializeDocument(*initial.snapshot);
    auto changed = static_cast<DocumentContent>(*initial.snapshot);
    changed.project.name = "Newer edit";
    const auto edited =
        coordinator.Commit(std::move(changed), initial.revision);
    Require(std::holds_alternative<DocumentView>(edited),
            "could not prepare save completion test");

    persistence::SaveSet saveSet;
    saveSet.project = true;
    saved = coordinator.RecordSavedFiles(serialized, saveSet, {},
                                         initial.projectToken);
    const auto* view = std::get_if<DocumentView>(&*saved);
    Require(view && view->dirty.project && view->dirty.variables,
            "old save completion marked newer or unselected content saved");

    const auto current = std::get<DocumentView>(coordinator.GetView());
    auto replacement = static_cast<DocumentContent>(*current.snapshot);
    const auto replacementBaseline =
        persistence::SerializeDocument(*current.snapshot);
    const auto replaced = coordinator.ReplaceProject(
        std::move(replacement), replacementBaseline, current.projectToken);
    Require(std::holds_alternative<DocumentView>(replaced),
            "could not replace project during save completion test");
    stale = coordinator.RecordSavedFiles(serialized, saveSet, {},
                                         initial.projectToken);
    const auto after = std::get<DocumentView>(coordinator.GetView());
    Require(!after.dirty.project,
            "stale save completion changed replacement project's baseline");
  });
  executor.RunAll();
  Require(stale && HasError(*stale, CoordinatorErrorCode::stale_project),
          "stale project save completion was accepted");
}

void TestWorkspaceServiceLifecycle() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::optional<std::unique_ptr<workspace::WorkspaceService>> workspace;
  executor.Post([&] {
    workspace = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
  });
  executor.RunAll();
  Require(workspace && *workspace,
          "workspace service was not created on the sequential executor");

  std::optional<workspace::WorkspaceOperationResult<std::monostate>>
      closeResult;
  executor.Post([&] {
    StartWorkspaceTask(executor, (*workspace)->CloseProject(true),
                       [&](auto result) { closeResult = std::move(result); });
  });
  executor.RunAll();
  Require(closeResult && std::holds_alternative<std::monostate>(*closeResult),
          "workspace service did not close the project");

  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-workspace-service-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "workspace test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto document = MakeTestDocument();
  document.project.variablesFile = "variables.chex";
  session::DocumentStore source{document};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());

  std::optional<workspace::WorkspaceOperationResult<DocumentView>> openResult;
  std::optional<workspace::WorkspaceOperationResult<DocumentView>>
      duplicateCreateResult;
  persistence::DocumentFiles duplicateFiles{
      root / "duplicate.chor",
      {{kTestTrajectoryUuid, root / "duplicate.traj"}},
      root / "duplicate.chex"};
  executor.Post([&] {
    StartWorkspaceTask(executor, (*workspace)->CreateProject(files, serialized),
                       [&](auto result) { openResult = std::move(result); });
    StartWorkspaceTask(
        executor, (*workspace)->CreateProject(duplicateFiles, serialized),
        [&](auto result) { duplicateCreateResult = std::move(result); });
  });
  for (int i = 0; i < 3000 && (!openResult || !duplicateCreateResult); ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  Require(openResult && std::holds_alternative<DocumentView>(*openResult) &&
              std::get<DocumentView>(*openResult).canEdit,
          "workspace service did not create and open a project");
  const auto* duplicateCreateError =
      duplicateCreateResult
          ? std::get_if<workspace::WorkspaceError>(&*duplicateCreateResult)
          : nullptr;
  Require(
      duplicateCreateError &&
          duplicateCreateError->code ==
              workspace::WorkspaceErrorCode::project_transition_in_progress &&
          !std::filesystem::exists(duplicateFiles.project) &&
          !std::filesystem::exists(duplicateFiles.variables) &&
          !std::filesystem::exists(
              duplicateFiles.trajectories.at(kTestTrajectoryUuid)),
      "concurrent project creation was not rejected");
  auto openedRevision = std::get<DocumentView>(*openResult).revision;

  std::optional<workspace::WorkspaceOperationResult<DocumentView>> busyReload;
  executor.Post([&] {
    filesystem.Hold();
    StartWorkspaceTask(executor, (*workspace)->ReloadProject(files),
                       [&](auto result) { busyReload = std::move(result); });
  });
  executor.RunAll();
  Require(!busyReload, "workspace lifecycle did not queue reload");
  filesystem.Release();
  for (int i = 0; i < 3000 && !busyReload; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  Require(busyReload && std::holds_alternative<DocumentView>(*busyReload) &&
              std::get<DocumentView>(*busyReload).canEdit,
          "queued workspace reload did not complete");
  openedRevision = std::get<DocumentView>(*busyReload).revision;

  auto changed = static_cast<DocumentContent>(MakeTestDocument());
  changed.project.name = "Unsaved";
  std::optional<OperationResult<DocumentView>> editResult;
  std::optional<workspace::WorkspaceOperationResult<DocumentView>> staleReload;
  executor.Post([&] {
    StartWorkspaceTask(executor, (*workspace)->ReloadProject(files),
                       [&](auto result) { staleReload = std::move(result); });
    editResult = coordinator.Commit(changed, openedRevision);
  });
  executor.RunAll();
  Require(editResult && HasError(*editResult,
                                 CoordinatorErrorCode::file_work_in_progress),
          "workspace accepted an edit during a project transition");
  for (int i = 0; i < 3000 && !staleReload; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  Require(staleReload && std::holds_alternative<DocumentView>(*staleReload),
          "reload failed after rejecting a concurrent edit");
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    editResult = coordinator.Commit(std::move(changed), view.revision);
  });
  executor.RunAll();
  Require(editResult && std::holds_alternative<DocumentView>(*editResult),
          "workspace setup edit failed after the transition");

  std::optional<workspace::WorkspaceOperationResult<std::monostate>> dirtyClose;
  executor.Post([&] {
    StartWorkspaceTask(executor, (*workspace)->CloseProject(),
                       [&](auto result) { dirtyClose = std::move(result); });
  });
  executor.RunAll();
  Require(dirtyClose && std::get_if<workspace::WorkspaceError>(&*dirtyClose) &&
              std::get<workspace::WorkspaceError>(*dirtyClose).code ==
                  workspace::WorkspaceErrorCode::unsaved_changes,
          "workspace close discarded unsaved changes without permission");

  std::optional<workspace::WorkspaceOperationResult<DocumentView>>
      replaceResult;
  executor.Post([&] {
    StartWorkspaceTask(executor, (*workspace)->ReplaceProject(files),
                       [&](auto result) { replaceResult = std::move(result); });
  });
  executor.RunAll();
  Require(replaceResult &&
              std::get_if<workspace::WorkspaceError>(&*replaceResult) &&
              std::get<workspace::WorkspaceError>(*replaceResult).code ==
                  workspace::WorkspaceErrorCode::unsaved_changes,
          "workspace replacement overwrote unsaved document changes");

  std::optional<workspace::WorkspaceOperationResult<std::monostate>>
      shutdownResult;
  executor.Post([&] { shutdownResult = (*workspace)->Shutdown(); });
  executor.RunAll();
  Require(
      shutdownResult && std::holds_alternative<std::monostate>(*shutdownResult),
      "workspace service did not shut down");
  executor.Post([&] {
    Require(std::holds_alternative<DocumentView>(coordinator.GetView()),
            "workspace shutdown stopped the shared coordinator");
  });
  executor.RunAll();
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(root);
}

void TestWorkspaceCreatedAfterClose() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::unique_ptr<workspace::WorkspaceService> service;
  std::optional<workspace::WorkspaceOperationResult<DocumentView>> result;
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-missing-project-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  persistence::DocumentFiles files{
      root / "project.chor", {}, root / "variables.chex"};
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    Require(
        std::holds_alternative<ProjectToken>(coordinator.CloseProject(token)),
        "could not close project before constructing workspace");
    service = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    StartWorkspaceTask(executor, service->OpenProject(files),
                       [&](auto value) { result = std::move(value); });
  });
  executor.RunAll();
  for (int i = 0; i < 3000 && !result; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  const auto* error =
      result ? std::get_if<workspace::WorkspaceError>(&*result) : nullptr;
  Require(
      error && error->code == workspace::WorkspaceErrorCode::io_error,
      "workspace created after close did not use the current project token");
  executor.Post([&] {
    Require(std::holds_alternative<DocumentView>(
                service->CreateInMemoryProject(MakeTestDocument())),
            "could not open in-memory project");
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    Require(
        std::holds_alternative<ProjectToken>(coordinator.CloseProject(token)),
        "could not close project directly");
    Require(std::holds_alternative<DocumentView>(
                service->CreateInMemoryProject(MakeTestDocument())),
            "workspace did not refresh the coordinator lifecycle");
    static_cast<void>(service->Shutdown());
  });
  executor.RunAll();
  service->WaitForWorkers();
}

void TestTrajectoryCompletionAfterCommitFailure() {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-trajectory-completion-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "trajectory completion test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  session::DocumentStore source{initial};
  workspace::CreateProjectFiles(
      files, persistence::SerializeDocument(*source.Snapshot()));
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<workspace::WorkspaceService> service;
  std::optional<workspace::WorkspaceOperationResult<DocumentView>> opened;
  const auto waitFor = [&](const auto& predicate) {
    for (int i = 0; i < 3000 && !predicate(); ++i) {
      executor.RunAll();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    executor.RunAll();
    return predicate();
  };
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    Require(
        std::holds_alternative<ProjectToken>(coordinator.CloseProject(token)),
        "could not close initial project");
    service = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    StartWorkspaceTask(executor, service->OpenProject(files),
                       [&](auto result) { opened = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] { return opened.has_value(); }) &&
              std::holds_alternative<DocumentView>(*opened),
          "could not open trajectory completion project");

  std::optional<workspace::WorkspaceOperationResult<std::monostate>> result;
  int bindingNotifications = 0;
  executor.Post([&] {
    coordinator.SubscribeProjectFiles(
        [&](const ProjectFilesEvent&) { ++bindingNotifications; });
  });
  executor.RunAll();
  bindingNotifications = 0;
  executor.Post([&] {
    StartWorkspaceTask(executor,
                       service->DeleteTrajectory(files, kTestTrajectoryUuid),
                       [&](auto value) { result = std::move(value); });
    executor.FailExecutorPostAfter(0);
  });
  executor.RunAll();
  Require(waitFor([&] { return result.has_value(); }) &&
              std::holds_alternative<std::monostate>(*result),
          "trajectory deletion did not survive a failed document notification");
  bool fileAttemptFinished = false;
  Require(waitFor([&] {
            executor.Post([&] {
              fileAttemptFinished = !filesystem.queue.FreezesChanges();
            });
            executor.RunAll();
            return fileAttemptFinished;
          }),
          "trajectory deletion file attempt did not finish");
  bool consistent = false;
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    const auto binding = std::get<std::optional<persistence::DocumentFiles>>(
        coordinator.GetProjectFiles());
    const auto pending = std::get<PendingTrajectoryFiles>(
        coordinator.GetPendingTrajectoryFiles(view.projectToken));
    consistent = !view.snapshot->trajectories.find(kTestTrajectoryUuid) &&
                 binding &&
                 !binding->trajectories.contains(kTestTrajectoryUuid) &&
                 pending.remove.empty();
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "workspace did not shut down");
  });
  executor.RunAll();
  service->WaitForWorkers();
  Require(
      consistent && bindingNotifications == 1 &&
          !std::filesystem::exists(files.trajectories.at(kTestTrajectoryUuid)),
      "failed document notification lost the file-binding notification");
  service.reset();
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
}

void TestRejectedTrajectoryChangeDoesNotWrite() {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-trajectory-rejected-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "trajectory rejection test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);

  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<workspace::WorkspaceService> service;
  constexpr auto newId = "00000000-0000-4000-8000-000000002101";
  const auto newFile = root / "new.traj";
  std::optional<workspace::WorkspaceOperationResult<std::monostate>> result;
  bool resultOnExecutor = false;
  bool nextOperationRan = false;
  bool nextOperationSawNoFile = false;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto opened = coordinator.ReplaceProject(initial, serialized, token);
    const auto view = std::get<DocumentView>(opened);
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, view.projectToken)),
            "could not bind trajectory rejection test project");
    service = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    auto trajectory = initial.trajectories.at(kTestTrajectoryUuid);
    trajectory.uuid = newId;
    auto target = files;
    target.trajectories.emplace(newId, newFile);
    StartWorkspaceTask(
        executor,
        service->CreateTrajectory(target, newId,
                                  wpi::util::json{trajectory}.to_string()),
        [&](auto value) {
          resultOnExecutor = executor.IsCurrent();
          result = std::move(value);
        });
    Require(
        std::holds_alternative<std::monostate>(coordinator.QuiesceChanges()),
        "could not reject the pending document commit");
    filesystem.queue.Enqueue([&] {
      nextOperationRan = true;
      nextOperationSawNoFile = !std::filesystem::exists(newFile);
    });
  });
  executor.RunAll();
  for (int i = 0; i < 3000 && (!result || !nextOperationRan); ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  const auto* error =
      result ? std::get_if<workspace::WorkspaceError>(&*result) : nullptr;
  Require(error && error->message == "document coordinator is stopped" &&
              resultOnExecutor && nextOperationRan && nextOperationSawNoFile,
          "rejected trajectory change wrote a file before the next operation");
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    Require(!view.snapshot->trajectories.find(newId),
            "failed trajectory commit changed the document");
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "workspace did not shut down");
  });
  executor.RunAll();
  service->WaitForWorkers();
  service.reset();
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
}

void TestWorkspaceDeletionAllowsProjectSave() {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-workspace-concurrency-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "workspace concurrency directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);

  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<persistence::PersistenceService> persistenceService;
  std::unique_ptr<workspace::WorkspaceService> workspaceService;
  std::promise<void> blocked;
  auto blockedFuture = blocked.get_future();
  std::promise<void> release;
  auto gate = release.get_future().share();
  std::optional<workspace::WorkspaceOperationResult<std::monostate>> deletion;
  bool projectSaved = false;
  bool editsFrozen = false;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, serialized, token));
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, view.projectToken)),
            "could not bind workspace concurrency project");
    coordinator.SubscribeStatus([&](const ServiceStatusEvent& event) {
      if (event.status && event.status->service == ServiceKind::persistence &&
          event.status->operationId == "project" &&
          event.status->state == ServiceStatusState::succeeded) {
        projectSaved = true;
      }
    });
    persistenceService = std::make_unique<persistence::PersistenceService>(
        coordinator, executor, filesystem.queue);
    workspaceService = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    Require(std::holds_alternative<std::monostate>(
                persistenceService->Bind(files, view.projectToken)),
            "could not bind workspace concurrency persistence");
    filesystem.queue.FileActors().Submit(
        {view.projectToken, filesystem::LogicalFileKind::trajectory,
         kTestTrajectoryUuid},
        false,
        [&] {
          blocked.set_value();
          gate.wait();
        },
        [](filesystem::FileOperationResult, std::exception_ptr error) {
          Require(!error, "trajectory actor blocker failed");
        });
    StartWorkspaceTask(
        executor,
        workspaceService->DeleteTrajectory(files, kTestTrajectoryUuid),
        [&](auto result) { deletion = std::move(result); });
  });
  executor.RunAll();
  const bool actorBlocked = blockedFuture.wait_for(std::chrono::seconds{3}) ==
                            std::future_status::ready;
  bool savedDuringDeletion = false;
  for (int i = 0; i < 3000 && !savedDuringDeletion; ++i) {
    executor.Post([&] {
      const auto view = std::get<DocumentView>(coordinator.GetView());
      const auto pending = std::get<PendingTrajectoryFiles>(
          coordinator.GetPendingTrajectoryFiles(view.projectToken));
      savedDuringDeletion = pending.remove.contains(kTestTrajectoryUuid) &&
                            projectSaved && deletion.has_value() &&
                            std::holds_alternative<std::monostate>(*deletion);
      editsFrozen = !view.canEdit;
    });
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  release.set_value();
  bool fileAttemptFinished = false;
  for (int i = 0; i < 3000 && !fileAttemptFinished; ++i) {
    executor.Post(
        [&] { fileAttemptFinished = !filesystem.queue.FreezesChanges(); });
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  const bool deletionSucceeded =
      fileAttemptFinished && deletion &&
      std::holds_alternative<std::monostate>(*deletion) &&
      !std::filesystem::exists(files.trajectories.at(kTestTrajectoryUuid));
  executor.Post([&] {
    Require(
        std::holds_alternative<std::monostate>(workspaceService->Shutdown()),
        "workspace did not shut down");
    persistenceService->Quiesce();
  });
  executor.RunAll();
  workspaceService->WaitForWorkers();
  executor.Post([&] {
    Require(
        std::holds_alternative<std::monostate>(persistenceService->Shutdown()),
        "persistence did not shut down");
  });
  executor.RunAll();
  workspaceService.reset();
  persistenceService.reset();
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
  Require(actorBlocked && savedDuringDeletion && editsFrozen,
          "workspace did not return early while keeping edits frozen");
  Require(deletionSucceeded, "workspace deletion did not finish");
}

void TestWorkspaceDeletionWaitsOnlyForAffectedFile() {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-workspace-admission-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "workspace admission directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);

  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<workspace::WorkspaceService> service;
  filesystem::FilesystemQueue::FileCompletion trajectory;
  filesystem::FilesystemQueue::FileCompletion project;
  std::optional<workspace::WorkspaceOperationResult<std::monostate>> deletion;
  bool retainedBeforeCompletion = false;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, serialized, token));
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, view.projectToken)),
            "could not bind workspace admission project");
    service = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    filesystem.queue.EnqueueFileWork(
        {view.projectToken, filesystem::LogicalFileKind::trajectory,
         kTestTrajectoryUuid},
        [&](auto completion) { trajectory = std::move(completion); });
    filesystem.queue.EnqueueFileWork(
        {view.projectToken, filesystem::LogicalFileKind::project, {}},
        [&](auto completion) { project = std::move(completion); });
    StartWorkspaceTask(executor,
                       service->DeleteTrajectory(files, kTestTrajectoryUuid),
                       [&](auto result) { deletion = std::move(result); });
  });
  executor.RunAll();
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    retainedBeforeCompletion =
        view.snapshot->trajectories.find(kTestTrajectoryUuid) && !deletion;
    trajectory([] {});
  });
  executor.RunAll();
  for (int i = 0; i < 3000 && !deletion; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  const bool committedWhileProjectBusy =
      deletion && std::holds_alternative<std::monostate>(*deletion);
  executor.Post([&] { project([] {}); });
  executor.RunAll();
  bool finished = false;
  for (int i = 0; i < 3000 && !finished; ++i) {
    executor.Post([&] { finished = !filesystem.queue.FreezesChanges(); });
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.Post([&] {
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "workspace did not shut down");
  });
  executor.RunAll();
  service->WaitForWorkers();
  service.reset();
  const bool removed =
      !std::filesystem::exists(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
  Require(retainedBeforeCompletion && committedWhileProjectBusy && finished &&
              removed,
          "workspace did not order the affected file independently");
}

void TestWorkspaceCreateWaitsForPendingDeletions() {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-pending-delete-create-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "pending deletion test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);
  const auto original = files.trajectories.at(kTestTrajectoryUuid);
  const auto backup = root / "route.backup";
  std::filesystem::rename(original, backup);
  Require(std::filesystem::create_directory(original),
          "could not create failed deletion fixture");

  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<persistence::PersistenceService> persistenceService;
  std::unique_ptr<workspace::WorkspaceService> workspaceService;
  std::vector<ServiceStatusEvent> statuses;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, serialized, token));
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, view.projectToken)),
            "could not bind pending deletion project");
    coordinator.SubscribeStatus(
        [&](const ServiceStatusEvent& event) { statuses.push_back(event); });
    persistenceService = std::make_unique<persistence::PersistenceService>(
        coordinator, executor, filesystem.queue);
    workspaceService = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    Require(std::holds_alternative<std::monostate>(
                persistenceService->Bind(files, view.projectToken)),
            "could not bind pending deletion persistence");
  });
  executor.RunAll();
  const auto waitFor = [&](const auto& predicate) {
    for (int i = 0; i < 3000 && !predicate(); ++i) {
      executor.RunAll();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    executor.RunAll();
    return predicate();
  };
  const auto failed = [&](const std::string& id) {
    return std::any_of(
        statuses.begin(), statuses.end(), [&](const auto& event) {
          return event.status &&
                 event.status->service == ServiceKind::workspace &&
                 event.status->operationId == id &&
                 event.status->state == ServiceStatusState::failed;
        });
  };
  std::optional<workspace::WorkspaceOperationResult<std::monostate>> deletion;
  executor.Post([&] {
    StartWorkspaceTask(
        executor,
        workspaceService->DeleteTrajectory(files, kTestTrajectoryUuid),
        [&](auto result) { deletion = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] {
            return deletion.has_value() &&
                   failed(std::string{"trajectory:"} + kTestTrajectoryUuid);
          }) &&
              std::holds_alternative<std::monostate>(*deletion),
          "initial deletion failure was not reported");

  constexpr auto newId = "00000000-0000-4000-8000-000000002100";
  const auto newFile = root / "new.traj";
  std::optional<workspace::WorkspaceOperationResult<std::monostate>> creation;
  executor.Post([&] {
    auto target = std::get<std::optional<persistence::DocumentFiles>>(
                      coordinator.GetProjectFiles())
                      .value();
    target.trajectories.emplace(newId, newFile);
    auto trajectory = MakeTestDocument().trajectories.at(kTestTrajectoryUuid);
    trajectory.uuid = newId;
    trajectory.params.waypoints[0].uuid =
        "00000000-0000-4000-8000-000000002102";
    trajectory.params.waypoints[1].uuid =
        "00000000-0000-4000-8000-000000002103";
    StartWorkspaceTask(
        executor,
        workspaceService->CreateTrajectory(
            target, newId, wpi::util::json{trajectory}.to_string()),
        [&](auto result) { creation = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] {
            return creation.has_value() &&
                   failed(std::string{"trajectory:"} + newId);
          }) &&
              std::holds_alternative<std::monostate>(*creation) &&
              !std::filesystem::exists(newFile),
          "workspace created a trajectory before pending deletion succeeded");

  std::filesystem::remove(original);
  std::filesystem::rename(backup, original);
  executor.Post([&] {
    Require(std::holds_alternative<std::monostate>(persistenceService->Retry()),
            "could not retry pending file changes");
  });
  executor.RunAll();
  bool completed = false;
  Require(waitFor([&] {
            executor.Post([&] {
              const auto view = std::get<DocumentView>(coordinator.GetView());
              const auto pending = std::get<PendingTrajectoryFiles>(
                  coordinator.GetPendingTrajectoryFiles(view.projectToken));
              completed = pending.remove.empty() && pending.create.empty() &&
                          !view.dirty.project &&
                          !view.dirty.trajectories.at(newId);
            });
            executor.RunAll();
            return completed && std::filesystem::exists(newFile);
          }),
          "retry did not delete the old file before creating the new one");
  executor.Post([&] {
    Require(
        std::holds_alternative<std::monostate>(workspaceService->Shutdown()),
        "workspace did not shut down");
    persistenceService->Quiesce();
  });
  executor.RunAll();
  workspaceService->WaitForWorkers();
  executor.Post([&] {
    Require(
        std::holds_alternative<std::monostate>(persistenceService->Shutdown()),
        "persistence did not shut down");
  });
  executor.RunAll();
  workspaceService.reset();
  persistenceService.reset();
  std::filesystem::remove(newFile);
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
}

void TestFailedTrajectoryDeletionRetryAndUndo() {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-deletion-retry-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "deletion retry test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);

  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<persistence::PersistenceService> persistenceService;
  std::unique_ptr<workspace::WorkspaceService> workspaceService;
  std::vector<ServiceStatusEvent> statuses;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto opened = coordinator.ReplaceProject(initial, serialized, token);
    const auto view = std::get<DocumentView>(opened);
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, view.projectToken)),
            "could not bind deletion retry project");
    coordinator.SubscribeStatus(
        [&](const ServiceStatusEvent& event) { statuses.push_back(event); });
    persistenceService = std::make_unique<persistence::PersistenceService>(
        coordinator, executor, filesystem.queue);
    workspaceService = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    Require(std::holds_alternative<std::monostate>(
                persistenceService->Bind(files, view.projectToken)),
            "could not bind deletion retry persistence");
  });
  executor.RunAll();
  const auto waitFor = [&](const auto& predicate) {
    for (int i = 0; i < 3000 && !predicate(); ++i) {
      executor.RunAll();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    executor.RunAll();
    return predicate();
  };
  const auto trajectoryFile = files.trajectories.at(kTestTrajectoryUuid);
  const auto backup = root / "route.backup";
  std::filesystem::rename(trajectoryFile, backup);
  Require(std::filesystem::create_directory(trajectoryFile),
          "could not create failed deletion fixture");

  std::optional<workspace::WorkspaceOperationResult<std::monostate>> deletion;
  executor.Post([&] {
    StartWorkspaceTask(
        executor,
        workspaceService->DeleteTrajectory(files, kTestTrajectoryUuid),
        [&](auto result) { deletion = std::move(result); });
  });
  executor.RunAll();
  Require(
      waitFor([&] {
        return deletion.has_value() &&
               std::any_of(
                   statuses.begin(), statuses.end(), [](const auto& event) {
                     return event.status &&
                            event.status->service == ServiceKind::workspace &&
                            event.status->operationId ==
                                std::string{"trajectory:"} +
                                    kTestTrajectoryUuid &&
                            event.status->state == ServiceStatusState::failed;
                   });
      }) &&
          std::holds_alternative<std::monostate>(*deletion),
      "failed deletion was not reported after the in-memory commit");
  bool pendingDeletion = false;
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    const auto pending = std::get<PendingTrajectoryFiles>(
        coordinator.GetPendingTrajectoryFiles(view.projectToken));
    pendingDeletion = !view.snapshot->trajectories.find(kTestTrajectoryUuid) &&
                      view.dirty.project &&
                      pending.remove.contains(kTestTrajectoryUuid);
  });
  executor.RunAll();
  Require(pendingDeletion, "failed deletion was not retained for retry");

  std::optional<workspace::WorkspaceOperationResult<DocumentView>> history;
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->Undo(),
                       [&](auto result) { history = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] { return history.has_value(); }) &&
              std::holds_alternative<DocumentView>(*history),
          "undo of failed deletion did not restore the trajectory");
  bool cancelled = false;
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    const auto pending = std::get<PendingTrajectoryFiles>(
        coordinator.GetPendingTrajectoryFiles(view.projectToken));
    cancelled = view.snapshot->trajectories.find(kTestTrajectoryUuid) &&
                !pending.remove.contains(kTestTrajectoryUuid) &&
                !pending.create.contains(kTestTrajectoryUuid);
  });
  executor.RunAll();
  Require(cancelled, "undo did not cancel the pending deletion");

  std::filesystem::remove(trajectoryFile);
  std::filesystem::rename(backup, trajectoryFile);
  executor.Post([&] {
    Require(std::holds_alternative<std::monostate>(persistenceService->Retry()),
            "could not retry the restored trajectory");
  });
  executor.RunAll();
  bool clean = false;
  const auto checkClean = [&] {
    executor.Post([&] {
      const auto view = std::get<DocumentView>(coordinator.GetView());
      clean = !view.dirty.project && !view.dirty.variables &&
              !view.dirty.trajectories.at(kTestTrajectoryUuid);
    });
    executor.RunAll();
    return clean;
  };
  Require(waitFor(checkClean) && std::filesystem::exists(trajectoryFile),
          "undo retry did not retain the restored file");

  std::filesystem::rename(trajectoryFile, backup);
  Require(std::filesystem::create_directory(trajectoryFile),
          "could not recreate failed deletion fixture");
  history.reset();
  const auto statusBeforeRedo = statuses.size();
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->Redo(),
                       [&](auto result) { history = std::move(result); });
  });
  executor.RunAll();
  Require(
      waitFor([&] {
        return history.has_value() &&
               std::any_of(
                   statuses.begin() + statusBeforeRedo, statuses.end(),
                   [](const auto& event) {
                     return event.status &&
                            event.status->service == ServiceKind::workspace &&
                            event.status->operationId == "history" &&
                            event.status->state == ServiceStatusState::failed;
                   });
      }) &&
          std::holds_alternative<DocumentView>(*history),
      "failed redo deletion was not reported after the in-memory commit");
  std::filesystem::remove(trajectoryFile);
  std::filesystem::rename(backup, trajectoryFile);
  std::promise<void> deleteBlocked;
  auto deleteBlockedFuture = deleteBlocked.get_future();
  std::promise<void> releaseDelete;
  auto deleteGate = releaseDelete.get_future().share();
  executor.Post([&] {
    auto view = std::get<DocumentView>(coordinator.GetView());
    filesystem.queue.FileActors().Submit(
        {view.projectToken, filesystem::LogicalFileKind::trajectory,
         kTestTrajectoryUuid},
        false,
        [&] {
          deleteBlocked.set_value();
          deleteGate.wait();
        },
        [](filesystem::FileOperationResult, std::exception_ptr error) {
          Require(!error, "deletion actor blocker failed");
        });
    Require(std::holds_alternative<std::monostate>(persistenceService->Retry()),
            "could not retry deleting trajectory");
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.variablesSource += "\n";
    Require(std::holds_alternative<DocumentView>(
                coordinator.Commit(std::move(changed), view.revision)),
            "could not edit variables during pending deletion");
  });
  executor.RunAll();
  const bool deleteStarted =
      deleteBlockedFuture.wait_for(std::chrono::seconds{3}) ==
      std::future_status::ready;
  bool variablesSaved = false;
  const bool savedWhileBlocked = waitFor([&] {
    executor.Post([&] {
      variablesSaved =
          !std::get<DocumentView>(coordinator.GetView()).dirty.variables;
    });
    executor.RunAll();
    return variablesSaved;
  });
  releaseDelete.set_value();
  Require(deleteStarted && savedWhileBlocked,
          "pending deletion blocked an unrelated variables save");
  bool deletionComplete = false;
  Require(waitFor([&] {
            executor.Post([&] {
              const auto view = std::get<DocumentView>(coordinator.GetView());
              const auto pending = std::get<PendingTrajectoryFiles>(
                  coordinator.GetPendingTrajectoryFiles(view.projectToken));
              deletionComplete =
                  !view.dirty.project && pending.remove.empty() &&
                  !view.snapshot->trajectories.find(kTestTrajectoryUuid);
            });
            executor.RunAll();
            return deletionComplete && !std::filesystem::exists(trajectoryFile);
          }),
          "failed deletion did not complete on retry");
  executor.Post([&] {
    Require(
        std::holds_alternative<std::monostate>(workspaceService->Shutdown()),
        "workspace did not shut down");
    persistenceService->Quiesce();
  });
  executor.RunAll();
  workspaceService->WaitForWorkers();
  executor.Post([&] {
    Require(
        std::holds_alternative<std::monostate>(persistenceService->Shutdown()),
        "persistence did not shut down");
  });
  executor.RunAll();
  workspaceService.reset();
  persistenceService.reset();
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
}

void TestProjectTransitionWaitsForAcceptedSaves(bool replace, bool failSave) {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-close-save-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "close save test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);
  const auto variablesBackup = root / "variables.backup";
  if (failSave) {
    std::filesystem::rename(files.variables, variablesBackup);
    Require(std::filesystem::create_directory(files.variables),
            "could not create failed save fixture");
  }
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<persistence::PersistenceService> persistenceService;
  std::unique_ptr<workspace::WorkspaceService> workspaceService;
  std::optional<workspace::WorkspaceOperationResult<std::monostate>> closed;
  std::optional<workspace::WorkspaceOperationResult<DocumentView>> replaced;
  bool secondEditAccepted = false;
  bool closeWaited = false;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto opened = coordinator.ReplaceProject(initial, serialized, token);
    auto view = std::get<DocumentView>(opened);
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, view.projectToken)),
            "could not bind close save project");
    persistenceService = std::make_unique<persistence::PersistenceService>(
        coordinator, executor, filesystem.queue);
    workspaceService = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    Require(std::holds_alternative<std::monostate>(
                persistenceService->Bind(files, view.projectToken)),
            "could not bind close save persistence");
    coordinator.SubscribeStatus([&](const ServiceStatusEvent& event) {
      if (secondEditAccepted || !event.status ||
          event.status->operationId != "project" ||
          event.status->state != ServiceStatusState::running) {
        return;
      }
      const auto current = std::get<DocumentView>(coordinator.GetView());
      auto changed = static_cast<DocumentContent>(*current.snapshot);
      changed.project.name = "Second edit";
      secondEditAccepted = std::holds_alternative<DocumentView>(
          coordinator.Commit(std::move(changed), current.revision));
      if (replace) {
        StartWorkspaceTask(executor, workspaceService->ReplaceProject(files),
                           [&](auto result) { replaced = std::move(result); });
        closeWaited = !replaced.has_value();
      } else {
        StartWorkspaceTask(executor, workspaceService->CloseProject(),
                           [&](auto result) { closed = std::move(result); });
        closeWaited = !closed.has_value();
      }
    });
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "First edit";
    if (failSave) {
      changed.variablesSource += "\n";
    }
    Require(std::holds_alternative<DocumentView>(
                coordinator.Commit(std::move(changed), view.revision)),
            "could not start close save edit");
  });
  executor.RunAll();
  for (int i = 0; i < 3000 && !closed && !replaced; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  if (failSave) {
    const auto* error =
        replaced ? std::get_if<workspace::WorkspaceError>(&*replaced) : nullptr;
    Require(secondEditAccepted && closeWaited && error &&
                error->code == workspace::WorkspaceErrorCode::unsaved_changes,
            "replacement discarded changes after a failed save");
    executor.Post([&] {
      const auto view = std::get<DocumentView>(coordinator.GetView());
      Require(
          view.snapshot->project.name == "Second edit" && view.dirty.variables,
          "failed save did not preserve the edited project");
    });
    executor.RunAll();
  } else {
    Require(
        secondEditAccepted && closeWaited &&
            (replace
                 ? replaced && std::holds_alternative<DocumentView>(*replaced)
                 : closed && std::holds_alternative<std::monostate>(*closed)),
        "project transition did not wait for accepted saves");
    Require(
        persistence::DeserializeDocument(persistence::ReadDocumentFiles(files))
                .project.name == "Second edit",
        "project transition lost an edit queued behind an active save");
  }
  executor.Post([&] {
    Require(
        std::holds_alternative<std::monostate>(workspaceService->Shutdown()),
        "workspace did not shut down");
    Require(
        std::holds_alternative<std::monostate>(persistenceService->Shutdown()),
        "persistence did not shut down");
  });
  executor.RunAll();
  workspaceService->WaitForWorkers();
  workspaceService.reset();
  persistenceService.reset();
  if (failSave) {
    std::filesystem::remove(files.variables);
    std::filesystem::rename(variablesBackup, files.variables);
  }
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
}

void TestConcurrentCloseRejectsStaleProject() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::unique_ptr<workspace::WorkspaceService> service;
  std::optional<workspace::WorkspaceOperationResult<std::monostate>> first;
  std::optional<workspace::WorkspaceOperationResult<std::monostate>> second;
  std::optional<workspace::WorkspaceOperationResult<DocumentView>> history;
  bool editRejected = false;
  std::promise<void> release;
  const auto ready = release.get_future().share();
  executor.Post([&] {
    service = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    filesystem.queue.Enqueue([&] {
      filesystem.queue.RunPhase([ready] { ready.wait(); },
                                [](std::exception_ptr) {});
    });
    StartWorkspaceTask(executor, service->CloseProject(true),
                       [&](auto result) { first = std::move(result); });
    StartWorkspaceTask(executor, service->CloseProject(true),
                       [&](auto result) { second = std::move(result); });
    StartWorkspaceTask(executor, service->Undo(),
                       [&](auto result) { history = std::move(result); });
    const auto view = std::get<DocumentView>(coordinator.GetView());
    editRejected = HasError(
        coordinator.Commit(static_cast<DocumentContent>(*view.snapshot),
                           view.revision),
        CoordinatorErrorCode::file_work_in_progress);
  });
  executor.RunAll();
  release.set_value();
  for (int i = 0; i < 3000 && (!first || !second); ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  const auto* error =
      second ? std::get_if<workspace::WorkspaceError>(&*second) : nullptr;
  const auto* historyError =
      history ? std::get_if<workspace::WorkspaceError>(&*history) : nullptr;
  Require(
      first && std::holds_alternative<std::monostate>(*first) && error &&
          error->code ==
              workspace::WorkspaceErrorCode::project_transition_in_progress &&
          historyError &&
          historyError->code ==
              workspace::WorkspaceErrorCode::project_transition_in_progress &&
          editRejected,
      "project transition did not reject concurrent requests");
  executor.Post([&] {
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "workspace did not shut down");
  });
  executor.RunAll();
  service->WaitForWorkers();
}

void TestAbandonedTransitionRemainsExclusive() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::unique_ptr<workspace::WorkspaceService> service;
  using CloseResult = workspace::WorkspaceOperationResult<std::monostate>;
  std::optional<coro::task<CloseResult>> abandoned;
  std::optional<CloseResult> concurrent;
  executor.Post([&] {
    service = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    filesystem.Hold();
    abandoned.emplace(service->CloseProject(true));
    abandoned->resume();
  });
  executor.RunAll();
  executor.Post([&] {
    abandoned.reset();
    StartWorkspaceTask(executor, service->CloseProject(true),
                       [&](auto result) { concurrent = std::move(result); });
  });
  executor.RunAll();
  const auto* error = concurrent
                          ? std::get_if<workspace::WorkspaceError>(&*concurrent)
                          : nullptr;
  const bool rejected =
      error &&
      error->code ==
          workspace::WorkspaceErrorCode::project_transition_in_progress;
  filesystem.Release();
  bool closed = false;
  for (int i = 0; i < 3000 && !closed; ++i) {
    executor.Post([&] {
      closed =
          HasError(coordinator.GetView(), CoordinatorErrorCode::project_closed);
    });
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  bool reopened = false;
  executor.Post([&] {
    reopened = std::holds_alternative<DocumentView>(
        service->CreateInMemoryProject(MakeTestDocument()));
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "workspace did not shut down");
  });
  executor.RunAll();
  service->WaitForWorkers();
  Require(rejected && closed && reopened,
          "an abandoned project transition lost its exclusive admission");
}

void TestAbandonedTransitionFailureReported(bool afterResult) {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::unique_ptr<workspace::WorkspaceService> service;
  std::optional<coro::task<workspace::WorkspaceOperationResult<std::monostate>>>
      abandoned;
  bool transitionEnded = false;
  std::ostringstream errors;
  auto* previous = std::cerr.rdbuf(errors.rdbuf());
  struct RestoreErrors {
    std::streambuf* previous;
    ~RestoreErrors() { std::cerr.rdbuf(previous); }
  } restore{previous};
  executor.Post([&] {
    service = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    filesystem.Hold();
    abandoned.emplace(service->CloseProject());
    abandoned->resume();
    filesystem.queue.AfterProjectTransition([&] {
      transitionEnded = true;
      if (afterResult) {
        executor.Post([&] { abandoned.reset(); });
      }
    });
  });
  executor.RunAll();
  if (!afterResult) {
    executor.Post([&] { abandoned.reset(); });
    executor.RunAll();
  }
  filesystem.Release();
  for (int i = 0; i < 3000 && !transitionEnded; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  executor.Post([&] {
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "workspace did not shut down");
  });
  executor.RunAll();
  service->WaitForWorkers();
  Require(transitionEnded &&
              errors.str().find("Abandoned workspace transition failed:") !=
                  std::string::npos,
          "abandoned transition failure was not reported");
}

void TestAbandonedTransitionRetries(bool replace) {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-abandoned-transition-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "abandoned transition directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);

  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<workspace::WorkspaceService> service;
  std::optional<coro::task<workspace::WorkspaceOperationResult<std::monostate>>>
      close;
  std::optional<coro::task<workspace::WorkspaceOperationResult<DocumentView>>>
      replacement;
  ProjectToken token;
  bool followup = false;
  bool transitioned = false;
  std::atomic_bool transitionEnded{false};
  std::atomic_bool drainedBeforeTransition{false};
  executor.Post([&] {
    const auto original =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, serialized, original));
    token = view.projectToken;
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, token)),
            "could not bind abandoned transition project");
    service = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    filesystem.Hold();
    if (replace) {
      replacement.emplace(service->ReplaceProject(files));
      replacement->resume();
    } else {
      close.emplace(service->CloseProject(true));
      close->resume();
    }
  });
  executor.RunAll();
  executor.Post([&] {
    filesystem.queue.EnqueueFileWork(
        {token, filesystem::LogicalFileKind::project, {}}, [&](auto finish) {
          followup = true;
          finish([] {});
        });
    close.reset();
    replacement.reset();
    filesystem.queue.AfterProjectTransition(
        [&] { transitionEnded.store(true); });
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "workspace did not shut down");
  });
  executor.RunAll();
  auto drained = std::async(std::launch::async, [&] {
    service->WaitForWorkers();
    drainedBeforeTransition.store(!transitionEnded.load());
  });
  filesystem.Release();
  for (int i = 0; i < 3000 &&
                  (!transitioned ||
                   drained.wait_for(std::chrono::milliseconds{0}) !=
                       std::future_status::ready);
       ++i) {
    executor.Post([&] {
      if (replace) {
        const auto current = coordinator.GetProjectToken();
        transitioned = std::holds_alternative<ProjectToken>(current) &&
                       std::get<ProjectToken>(current) != token;
      } else {
        transitioned = HasError(coordinator.GetView(),
                                CoordinatorErrorCode::project_closed);
      }
    });
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  Require(drained.wait_for(std::chrono::seconds{0}) == std::future_status::ready,
          "workspace shutdown did not drain the transition");
  drained.get();
  service.reset();
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
  Require(followup && transitioned && !drainedBeforeTransition.load(),
          "abandoned project transition did not retry after follow-up work");
}

void TestWorkspaceDestructionDrainsQueuedWork() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::unique_ptr<workspace::WorkspaceService> service;
  std::optional<workspace::WorkspaceOperationResult<DocumentView>> result;
  const auto missingProject =
      std::filesystem::temp_directory_path() /
      ("choreo-missing-project-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count())) /
      "project.chor";
  executor.Post([&] {
    service = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    StartWorkspaceTask(executor, service->CloseProject(true), [&](auto closed) {
      Require(std::holds_alternative<std::monostate>(closed),
              "could not close initial project");
      filesystem.Hold();
      StartWorkspaceTask(executor, service->OpenProject(missingProject),
                         [&](auto opened) { result = std::move(opened); });
    });
  });
  executor.RunAll();
  auto destruction =
      std::async(std::launch::async,
                 [service = std::move(service)]() mutable { service.reset(); });
  const bool waited = destruction.wait_for(std::chrono::milliseconds{10}) !=
                      std::future_status::ready;
  filesystem.Release();
  for (int i = 0;
       i < 3000 && destruction.wait_for(std::chrono::milliseconds{0}) !=
                       std::future_status::ready;
       ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  destruction.get();
  Require(waited && result &&
              std::holds_alternative<workspace::WorkspaceError>(*result),
          "workspace destruction did not drain accepted work");
  executor.Post([&] {
    service = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    filesystem.queue.Shutdown();
    Require(
        std::holds_alternative<workspace::WorkspaceError>(service->Shutdown()),
        "workspace accepted shutdown without a drain barrier");
    service.reset();
  });
  executor.RunAll();
}

void TestQuiescedChangesAllowSaveCompletion() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  executor.Post([&] {
    coordinator.AttachFilesystemQueue(filesystem.queue);
    const auto view = std::get<DocumentView>(coordinator.GetView());
    const auto serialized = persistence::SerializeDocument(*view.snapshot);
    Require(
        std::holds_alternative<std::monostate>(coordinator.QuiesceChanges()),
        "could not quiesce document changes");
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "Too late";
    Require(HasError(coordinator.Commit(std::move(changed), view.revision),
                     CoordinatorErrorCode::coordinator_stopped) &&
                HasError(coordinator.Undo(),
                         CoordinatorErrorCode::coordinator_stopped) &&
                HasError(coordinator.CloseProject(view.projectToken),
                         CoordinatorErrorCode::coordinator_stopped),
            "quiesced coordinator accepted a document or project change");
    filesystem.queue.Enqueue([] {});
    persistence::SaveSet saveSet;
    saveSet.project = true;
    Require(std::holds_alternative<DocumentView>(coordinator.RecordSavedFiles(
                serialized, saveSet, {}, view.projectToken)),
            "quiesced coordinator rejected a save completion");
  });
  executor.RunAll();
}

void TestFileWorkGuardsProjectLifetime() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  ProjectToken token;
  bool blocked = false;
  bool completed = false;
  executor.Post([&] {
    token = std::get<DocumentView>(coordinator.GetView()).projectToken;
    coordinator.AttachFilesystemQueue(filesystem.queue);
    filesystem.Hold();
    blocked = HasError(coordinator.CloseProject(token),
                       CoordinatorErrorCode::file_work_in_progress) &&
              HasError(coordinator.Shutdown(),
                       CoordinatorErrorCode::file_work_in_progress);
  });
  executor.RunAll();
  filesystem.Release();
  executor.Post([&] {
    completed =
        std::holds_alternative<ProjectToken>(coordinator.CloseProject(token));
  });
  executor.RunAll();
  Require(blocked && completed,
          "queued file work did not guard the project lifetime");
}

void TestFileWorkCompletionOrdering() {
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::vector<std::string> events;
  executor.Post([&] {
    coordinator.AttachFilesystemQueue(filesystem.queue);
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    coordinator.SubscribeProjectFiles(
        [&](const ProjectFilesEvent&) { events.emplace_back("bindings"); });
    filesystem.queue.Enqueue([&] {
      persistence::DocumentFiles files{"project.chor", {}, "variables.chex"};
      Require(std::holds_alternative<std::monostate>(
                  coordinator.SetProjectFiles(files, token)),
              "could not apply bindings during file-work completion");
      filesystem.queue.Enqueue([&] {
        const auto files = coordinator.GetProjectFiles();
        const auto* binding =
            std::get_if<std::optional<persistence::DocumentFiles>>(&files);
        Require(binding && *binding, "next operation observed stale bindings");
        events.emplace_back("next");
      });
    });
  });
  executor.RunAll();
  Require(events.size() == 2 && events.front() == "next" &&
              events.back() == "bindings",
          "queued operation did not observe applied bindings");
}

Trajectory MakeGeneratedForView(const DocumentView& view);

coro::task<void> CaptureFlush(
    persistence::PersistenceService& service,
    std::optional<OperationResult<std::monostate>>& result,
    std::exception_ptr& error) {
  try {
    result = co_await service.FlushAsync();
  } catch (...) {
    error = std::current_exception();
  }
}

void TestIndependentPersistenceAndUndo() {
  using namespace std::chrono_literals;
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-independent-persistence-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "independent persistence test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  initial.project.variablesFile = "variables.chex";
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);

  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<persistence::PersistenceService> service;
  std::promise<void> started;
  auto startedFuture = started.get_future();
  std::promise<void> release;
  auto gate = release.get_future().share();
  bool blockerFinished = false;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, serialized, token));
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, view.projectToken)),
            "could not bind independent persistence files");
    service = std::make_unique<persistence::PersistenceService>(
        coordinator, executor, filesystem.queue);
    Require(std::holds_alternative<std::monostate>(
                service->Bind(files, view.projectToken)),
            "could not start independent persistence");
    filesystem.queue.FileActors().Submit(
        {view.projectToken, filesystem::LogicalFileKind::project, {}}, false,
        [&] {
          started.set_value();
          gate.wait();
        },
        [&](filesystem::FileOperationResult, std::exception_ptr error) {
          Require(!error, "blocked file actor failed");
          blockerFinished = true;
        });
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "temporary edit";
    const auto edited = std::get<DocumentView>(
        coordinator.Commit(std::move(changed), view.revision));
    Require(std::holds_alternative<std::monostate>(service->Retry()),
            "could not schedule blocked project save");
    changed = static_cast<DocumentContent>(*edited.snapshot);
    changed.project.name = initial.project.name;
    changed.variablesSource += "\n";
    Require(std::holds_alternative<DocumentView>(
                coordinator.Commit(std::move(changed), edited.revision)),
            "could not revert project and edit variables");
  });
  executor.RunAll();
  const bool actorStarted =
      startedFuture.wait_for(3s) == std::future_status::ready;
  bool variablesSaved = false;
  for (int i = 0; i < 3000 && !variablesSaved; ++i) {
    executor.RunAll();
    executor.Post([&] {
      variablesSaved =
          !std::get<DocumentView>(coordinator.GetView()).dirty.variables;
    });
    executor.RunAll();
    if (!variablesSaved) {
      std::this_thread::sleep_for(1ms);
    }
  }
  release.set_value();
  bool idle = false;
  bool clean = false;
  for (int i = 0; i < 3000 && (!idle || !clean); ++i) {
    executor.RunAll();
    executor.Post([&] {
      const auto view = std::get<DocumentView>(coordinator.GetView());
      clean = !view.dirty.project && !view.dirty.variables;
      idle = !filesystem.queue.Busy();
    });
    executor.RunAll();
    if (!idle || !clean) {
      std::this_thread::sleep_for(1ms);
    }
  }
  Require(
      actorStarted && variablesSaved && blockerFinished,
      "an unrelated save did not finish while the project actor was blocked");
  Require(idle && clean, "reverted project was not saved after an older write");
  const auto saved =
      persistence::DeserializeDocument(persistence::ReadDocumentFiles(files));
  Require(saved.project.name == initial.project.name &&
              saved.variablesSource == initial.variablesSource + "\n",
          "independent persistence did not retain the latest file contents");
  executor.Post([&] {
    service->Quiesce();
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "independent persistence did not shut down");
  });
  executor.RunAll();
  service.reset();
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(root);
}

void TestPendingDeletionRevalidatedAfterWorkspace() {
  using namespace std::chrono_literals;
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-deletion-revalidation-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "deletion revalidation directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  initial.project.variablesFile = "variables.chex";
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);
  const auto trajectoryFile = files.trajectories.at(kTestTrajectoryUuid);

  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<persistence::PersistenceService> service;
  std::unique_ptr<workspace::WorkspaceService> workspaceService;
  std::promise<void> actorStarted;
  auto actorStartedFuture = actorStarted.get_future();
  std::promise<void> releaseActor;
  auto actorGate = releaseActor.get_future().share();
  bool markerQueued = false;
  bool markerWritten = false;
  std::optional<workspace::WorkspaceOperationResult<std::monostate>> result;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, serialized, token));
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, view.projectToken)),
            "could not bind deletion revalidation project");
    coordinator.Subscribe([&](const DocumentEvent& event) {
      if (!markerQueued &&
          !event.snapshot->trajectories.find(kTestTrajectoryUuid)) {
        markerQueued = true;
        filesystem.queue.Enqueue([&] {
          std::ofstream marker{trajectoryFile, std::ios::binary};
          marker << "replacement";
          Require(static_cast<bool>(marker), "could not write replacement");
          markerWritten = true;
        });
      }
    });
    service = std::make_unique<persistence::PersistenceService>(
        coordinator, executor, filesystem.queue);
    workspaceService = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    Require(std::holds_alternative<std::monostate>(
                service->Bind(files, view.projectToken)),
            "could not bind deletion revalidation persistence");
    filesystem.queue.FileActors().Submit(
        {view.projectToken, filesystem::LogicalFileKind::trajectory,
         kTestTrajectoryUuid},
        false,
        [&] {
          actorStarted.set_value();
          actorGate.wait();
        },
        [](filesystem::FileOperationResult, std::exception_ptr error) {
          Require(!error, "deletion revalidation blocker failed");
        });
    StartWorkspaceTask(
        executor,
        workspaceService->DeleteTrajectory(files, kTestTrajectoryUuid),
        [&](auto value) { result = std::move(value); });
  });
  executor.RunAll();
  const bool started =
      actorStartedFuture.wait_for(3s) == std::future_status::ready;
  bool queuedBeforeRelease = false;
  for (int i = 0; i < 3000 && !queuedBeforeRelease; ++i) {
    executor.RunAll();
    queuedBeforeRelease = markerQueued;
    if (!queuedBeforeRelease) {
      std::this_thread::sleep_for(1ms);
    }
  }
  releaseActor.set_value();
  bool idle = false;
  for (int i = 0; i < 3000 && (!idle || !result); ++i) {
    executor.RunAll();
    executor.Post([&] { idle = !filesystem.queue.Busy(); });
    executor.RunAll();
    if (!idle || !result) {
      std::this_thread::sleep_for(1ms);
    }
  }
  Require(started && queuedBeforeRelease && idle && markerWritten && result &&
              std::holds_alternative<std::monostate>(*result) &&
              std::filesystem::exists(trajectoryFile),
          "stale pending deletion removed a replacement file");
  executor.Post([&] {
    Require(
        std::holds_alternative<std::monostate>(workspaceService->Shutdown()),
        "deletion revalidation workspace did not shut down");
    service->Quiesce();
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "deletion revalidation persistence did not shut down");
  });
  executor.RunAll();
  workspaceService->WaitForWorkers();
  workspaceService.reset();
  service.reset();
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(trajectoryFile);
  std::filesystem::remove(root);
}

void TestAutosaveRetriesAdmission() {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-autosave-admission-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "autosave admission directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  initial.project.variablesFile = "variables.chex";
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);

  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<persistence::PersistenceService> service;
  std::unique_ptr<workspace::WorkspaceService> workspaceService;
  std::vector<ServiceStatusEvent> statuses;
  std::optional<workspace::WorkspaceOperationResult<std::monostate>> closed;
  bool retryRejected = false;
  bool dirty = false;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, serialized, token));
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, view.projectToken)),
            "could not bind autosave admission project");
    coordinator.SubscribeStatus(
        [&](const ServiceStatusEvent& event) { statuses.push_back(event); });
    service = std::make_unique<persistence::PersistenceService>(
        coordinator, executor, filesystem.queue);
    workspaceService = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    Require(std::holds_alternative<std::monostate>(
                service->Bind(files, view.projectToken)),
            "could not bind autosave admission service");
    filesystem.Hold();
    for (std::size_t i = 0; i < 1024; ++i) {
      filesystem.queue.EnqueueFileWork(
          {view.projectToken, filesystem::LogicalFileKind::variables, {}},
          [](auto finish) { finish([] {}); });
    }
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "Admission retry";
    Require(std::holds_alternative<DocumentView>(
                coordinator.Commit(std::move(changed), view.revision)),
            "could not edit autosave admission project");
  });
  executor.RunAll();
  executor.Post([&] {
    dirty = std::get<DocumentView>(coordinator.GetView()).dirty.project;
    retryRejected = HasError(service->Retry(),
                             CoordinatorErrorCode::operation_failed);
    StartWorkspaceTask(executor, workspaceService->CloseProject(),
                       [&](auto result) { closed = std::move(result); });
  });
  executor.RunAll();
  const bool reported = std::any_of(
      statuses.begin(), statuses.end(), [](const ServiceStatusEvent& event) {
        return event.status && event.status->operationId == "project" &&
               event.status->state == ServiceStatusState::failed &&
               event.status->message.find("admission is full") !=
                   std::string::npos;
      });
  Require(dirty && retryRejected && reported && !closed,
          "overloaded autosave was not reported and kept dirty");
  filesystem.Release();
  for (int i = 0; i < 3000 && !closed; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  Require(closed && std::holds_alternative<std::monostate>(*closed) &&
              persistence::DeserializeDocument(
                  persistence::ReadDocumentFiles(files))
                      .project.name == "Admission retry",
          "project closed before the overloaded autosave retried");
  executor.Post([&] {
    Require(std::holds_alternative<std::monostate>(workspaceService->Shutdown()),
            "workspace did not shut down");
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "persistence did not shut down");
  });
  executor.RunAll();
  workspaceService->WaitForWorkers();
  workspaceService.reset();
  service.reset();
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
}

void TestAutosaveBacklogDoesNotRetryIoFailure() {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-autosave-backlog-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "autosave backlog directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  initial.project.variablesFile = "variables.chex";
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);
  const auto backup = root / "project.backup";
  std::filesystem::rename(files.project, backup);
  Require(std::filesystem::create_directory(files.project),
          "could not prepare project write failure");

  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<persistence::PersistenceService> service;
  std::vector<filesystem::FilesystemQueue::FileCompletion> held;
  std::vector<ServiceStatusEvent> statuses;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, serialized, token));
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, view.projectToken)),
            "could not bind autosave backlog project");
    coordinator.SubscribeStatus(
        [&](const ServiceStatusEvent& event) { statuses.push_back(event); });
    service = std::make_unique<persistence::PersistenceService>(
        coordinator, executor, filesystem.queue);
    Require(std::holds_alternative<std::monostate>(
                service->Bind(files, view.projectToken)),
            "could not bind autosave backlog service");
    for (std::size_t i = 0; i < 1023; ++i) {
      filesystem.queue.EnqueueFileWork(
          {view.projectToken, filesystem::LogicalFileKind::trajectory,
           "held"},
          [&](auto finish) { held.push_back(std::move(finish)); });
    }
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "Will fail";
    changed.variablesSource += "\n";
    Require(std::holds_alternative<DocumentView>(
                coordinator.Commit(std::move(changed), view.revision)),
            "could not edit autosave backlog project");
  });
  executor.RunAll();
  const auto variableSaved = [&] {
    return std::any_of(statuses.begin(), statuses.end(),
                       [](const ServiceStatusEvent& event) {
                         return event.status &&
                                event.status->operationId == "variables" &&
                                event.status->state ==
                                    ServiceStatusState::succeeded;
                       });
  };
  for (int i = 0; i < 3000 && !variableSaved(); ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  const bool saved = variableSaved();
  const auto projectAttempts = std::count_if(
      statuses.begin(), statuses.end(), [](const ServiceStatusEvent& event) {
        return event.status && event.status->operationId == "project" &&
               event.status->state == ServiceStatusState::running;
      });
  bool projectDirty = false;
  bool retryAccepted = false;
  std::filesystem::remove(files.project);
  std::filesystem::rename(backup, files.project);
  executor.Post([&] {
    projectDirty = std::get<DocumentView>(coordinator.GetView()).dirty.project;
    retryAccepted = std::holds_alternative<std::monostate>(service->Retry());
    for (auto& finish : held) {
      finish([] {});
    }
  });
  executor.RunAll();
  const auto projectSaved = [&] {
    return std::any_of(statuses.begin(), statuses.end(),
                       [](const ServiceStatusEvent& event) {
                         return event.status &&
                                event.status->operationId == "project" &&
                                event.status->state ==
                                    ServiceStatusState::succeeded;
                       });
  };
  for (int i = 0; i < 3000 && !projectSaved(); ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.Post([&] { service->Quiesce(); });
  executor.RunAll();
  std::optional<OperationResult<std::monostate>> stopped;
  for (int i = 0; i < 3000 && !stopped; ++i) {
    executor.Post([&] {
      auto result = service->Shutdown();
      if (std::holds_alternative<std::monostate>(result)) {
        stopped = std::move(result);
      }
    });
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  Require(stopped && saved && projectDirty && projectAttempts == 1 &&
              retryAccepted && projectSaved() &&
              persistence::DeserializeDocument(
                  persistence::ReadDocumentFiles(files))
                      .project.name == "Will fail",
          "an I/O failure starved another overloaded autosave");
  service.reset();
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
}

void TestPersistenceService() {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-persistence-service-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "persistence test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  initial.project.variablesFile = "variables.chex";
  session::DocumentStore source{initial};
  const auto serialized = persistence::SerializeDocument(*source.Snapshot());
  workspace::CreateProjectFiles(files, serialized);

  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<persistence::PersistenceService> service;
  std::vector<ServiceStatusEvent> statuses;
  bool closeBlocked = false;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    const auto opened = coordinator.ReplaceProject(initial, serialized, token);
    const auto view = std::get<DocumentView>(opened);
    Require(std::holds_alternative<std::monostate>(
                coordinator.SetProjectFiles(files, view.projectToken)),
            "could not set project file bindings");
    coordinator.SubscribeStatus(
        [&](const ServiceStatusEvent& event) { statuses.push_back(event); });
    service = std::make_unique<persistence::PersistenceService>(
        coordinator, executor, filesystem.queue);
    Require(std::holds_alternative<std::monostate>(
                service->Bind(files, view.projectToken)),
            "could not bind persistence service");
    auto first = static_cast<DocumentContent>(*view.snapshot);
    first.project.name = "First save";
    const auto firstView = std::get<DocumentView>(
        coordinator.Commit(std::move(first), view.revision));
    Require(std::holds_alternative<std::monostate>(service->Retry()),
            "could not schedule first save");
    auto second = static_cast<DocumentContent>(*firstView.snapshot);
    second.project.name = "Newer edit";
    static_cast<void>(
        coordinator.Commit(std::move(second), firstView.revision));
    closeBlocked = HasError(coordinator.CloseProject(view.projectToken),
                            CoordinatorErrorCode::file_work_in_progress);
  });
  executor.RunAll();
  Require(closeBlocked, "close was not blocked while a save was outstanding");

  const auto waitFor = [&](const auto& predicate) {
    for (int i = 0; i < 3000 && !predicate(); ++i) {
      executor.RunAll();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    executor.RunAll();
    return predicate();
  };
  const auto hasStatus = [&](const std::string& id, ServiceStatusState state) {
    return std::any_of(
        statuses.begin(), statuses.end(), [&](const ServiceStatusEvent& event) {
          return event.status && event.status->operationId == id &&
                 event.status->state == state;
        });
  };
  bool clean = false;
  const auto checkClean = [&] {
    executor.Post([&] {
      const auto view = std::get<DocumentView>(coordinator.GetView());
      clean = !view.dirty.project && !view.dirty.variables &&
              std::none_of(view.dirty.trajectories.begin(),
                           view.dirty.trajectories.end(),
                           [](const auto& item) { return item.second; });
    });
    executor.RunAll();
    return clean;
  };
  Require(waitFor([&] {
            return checkClean() &&
                   hasStatus("project", ServiceStatusState::succeeded);
          }),
          "autosave did not finish the newer edit");
  Require(
      persistence::DeserializeDocument(persistence::ReadDocumentFiles(files))
              .project.name == "Newer edit",
      "an older save overwrote the newer edit");

  const auto trajectoryFile = files.trajectories.at(kTestTrajectoryUuid);
  const auto readTrajectory = [&] {
    std::ifstream input{trajectoryFile, std::ios::binary};
    Require(static_cast<bool>(input), "could not read trajectory file");
    return std::string{std::istreambuf_iterator<char>{input},
                       std::istreambuf_iterator<char>{}};
  };
  std::filesystem::rename(files.variables, root / "variables.backup");
  Require(std::filesystem::create_directory(files.variables),
          "could not create the intentional save failure");
  executor.Post([&] {
    auto view = std::get<DocumentView>(coordinator.GetView());
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.variablesSource += "\n";
    view = std::get<DocumentView>(
        coordinator.Commit(std::move(changed), view.revision));
    Require(std::holds_alternative<std::monostate>(service->Retry()),
            "could not schedule the failing save");
    changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "Edited while saving failed";
    static_cast<void>(coordinator.Commit(std::move(changed), view.revision));
  });
  executor.RunAll();
  Require(waitFor([&] {
            return std::count_if(statuses.begin(), statuses.end(),
                                 [](const ServiceStatusEvent& event) {
                                   return event.status &&
                                          event.status->operationId ==
                                              "variables" &&
                                          event.status->state ==
                                              ServiceStatusState::failed;
                                 }) >= 2;
          }),
          "failed save did not retry the newer edit");
  Require(!checkClean(), "failed save incorrectly marked variables clean");
  const auto trajectorySuccesses = [&] {
    return std::count_if(
        statuses.begin(), statuses.end(), [](const ServiceStatusEvent& event) {
          return event.status &&
                 event.status->operationId ==
                     std::string{"trajectory:"} + kTestTrajectoryUuid &&
                 event.status->state == ServiceStatusState::succeeded;
        });
  };
  const auto previousTrajectorySuccesses = trajectorySuccesses();
  bool generationAccepted = false;
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    const auto result = coordinator.CommitGeneratedTrajectory(
        MakeGeneratedForView(view), view.projectToken);
    const auto* submitted = std::get_if<DocumentView>(&result);
    generationAccepted = submitted &&
                         submitted->snapshot->trajectories
                             .at(kTestTrajectoryUuid)
                             .output.has_value();
  });
  executor.RunAll();
  Require(generationAccepted, "generated output was not accepted immediately");
  Require(waitFor([&] {
            return trajectorySuccesses() > previousTrajectorySuccesses;
          }) &&
              wpi::util::json::parse_or_throw(readTrajectory())
                  .get<Trajectory>()
                  .output.has_value(),
          "generated output was not saved while variables save failed");
  std::filesystem::remove(files.variables);
  std::filesystem::rename(root / "variables.backup", files.variables);
  executor.Post([&] {
    Require(std::holds_alternative<std::monostate>(service->Retry()),
            "could not retry the failed save");
  });
  executor.RunAll();
  Require(waitFor(checkClean), "retry did not save the variables file");
  Require(
      persistence::DeserializeDocument(persistence::ReadDocumentFiles(files))
          .trajectories.at(kTestTrajectoryUuid)
          .output.has_value(),
      "retry did not retain the generated result");

  std::filesystem::rename(trajectoryFile, root / "trajectory.backup");
  Require(std::filesystem::create_directory(trajectoryFile),
          "could not create the intentional new-trajectory failure");
  executor.Post([&] {
    auto view = std::get<DocumentView>(coordinator.GetView());
    Require(std::holds_alternative<std::monostate>(
                service->Bind(files, view.projectToken, {kTestTrajectoryUuid})),
            "could not bind a new trajectory");
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    auto trajectory = changed.trajectories.at(kTestTrajectoryUuid);
    trajectory.name = "New trajectory";
    changed.trajectories =
        changed.trajectories.set(kTestTrajectoryUuid, trajectory);
    static_cast<void>(coordinator.Commit(std::move(changed), view.revision));
  });
  executor.RunAll();
  Require(waitFor([&] {
            return hasStatus(std::string{"trajectory:"} + kTestTrajectoryUuid,
                             ServiceStatusState::failed);
          }),
          "new trajectory save failure was not reported");
  std::filesystem::remove(trajectoryFile);
  std::promise<void> createBlocked;
  auto createBlockedFuture = createBlocked.get_future();
  std::promise<void> releaseCreate;
  auto createGate = releaseCreate.get_future().share();
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    filesystem.queue.FileActors().Submit(
        {view.projectToken, filesystem::LogicalFileKind::trajectory,
         kTestTrajectoryUuid},
        false,
        [&] {
          createBlocked.set_value();
          createGate.wait();
        },
        [](filesystem::FileOperationResult, std::exception_ptr error) {
          Require(!error, "trajectory actor blocker failed");
        });
    Require(std::holds_alternative<std::monostate>(service->Retry()),
            "could not retry the new trajectory");
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    auto trajectory = changed.trajectories.at(kTestTrajectoryUuid);
    trajectory.name = "Edited while creation was pending";
    changed.trajectories =
        changed.trajectories.set(kTestTrajectoryUuid, trajectory);
    Require(std::holds_alternative<DocumentView>(
                coordinator.Commit(std::move(changed), view.revision)),
            "could not edit the trajectory while creation was pending");
    Require(std::holds_alternative<std::monostate>(service->Retry()),
            "could not queue the newer trajectory save");
  });
  executor.RunAll();
  const bool createStarted =
      createBlockedFuture.wait_for(std::chrono::seconds{3}) ==
      std::future_status::ready;
  releaseCreate.set_value();
  Require(createStarted, "trajectory actor did not start");
  Require(waitFor(checkClean), "new trajectory retry did not save the file");
  Require(
      persistence::DeserializeDocument(persistence::ReadDocumentFiles(files))
              .trajectories.at(kTestTrajectoryUuid)
              .name == "Edited while creation was pending",
      "queued creation did not save the latest trajectory");
  executor.Post([&] {
    auto view = std::get<DocumentView>(coordinator.GetView());
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    auto trajectory = changed.trajectories.at(kTestTrajectoryUuid);
    trajectory.name = "Updated trajectory";
    changed.trajectories =
        changed.trajectories.set(kTestTrajectoryUuid, trajectory);
    static_cast<void>(coordinator.Commit(std::move(changed), view.revision));
  });
  executor.RunAll();
  Require(waitFor(checkClean), "saved new trajectory could not be updated");
  Require(
      persistence::DeserializeDocument(persistence::ReadDocumentFiles(files))
              .trajectories.at(kTestTrajectoryUuid)
              .name == "Updated trajectory",
      "new trajectory retry did not preserve subsequent updates");

  std::unique_ptr<workspace::WorkspaceService> workspaceService;
  bool generatedCreationRejected = false;
  constexpr auto newId = "00000000-0000-4000-8000-000000002100";
  std::optional<workspace::WorkspaceOperationResult<std::monostate>>
      admissionFailure;
  const auto statusBeforeAdmission = statuses.size();
  executor.Post([&] {
    workspaceService = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    auto otherFiles = files;
    otherFiles.trajectories.emplace(newId, root / "new.traj");
    auto trajectory = MakeTestDocument().trajectories.at(kTestTrajectoryUuid);
    trajectory.uuid = newId;
    trajectory.params.waypoints[0].uuid =
        "00000000-0000-4000-8000-000000002102";
    trajectory.params.waypoints[1].uuid =
        "00000000-0000-4000-8000-000000002103";
    executor.FailReservationAfter(1);
    StartWorkspaceTask(
        executor,
        workspaceService->CreateTrajectory(
            otherFiles, newId, wpi::util::json{trajectory}.to_string()),
        [&](auto result) { admissionFailure = std::move(result); });
  });
  executor.RunAll();
  Require(admissionFailure &&
              std::holds_alternative<workspace::WorkspaceError>(
                  *admissionFailure) &&
              std::any_of(
                  statuses.begin() + statusBeforeAdmission, statuses.end(),
                  [&](const ServiceStatusEvent& event) {
                    return event.status &&
                           event.status->operationId ==
                               std::string{"trajectory:"} + newId &&
                           event.status->state == ServiceStatusState::failed;
                  }) &&
              !std::filesystem::exists(root / "new.traj"),
          "trajectory admission failure did not publish failure");
  {
    std::ofstream collision{root / "new.traj"};
    collision << "existing trajectory";
  }
  const auto statusBeforeAbandonment = statuses.size();
  executor.Post([&] {
    auto otherFiles = files;
    otherFiles.trajectories.emplace(newId, root / "new.traj");
    auto trajectory = MakeTestDocument().trajectories.at(kTestTrajectoryUuid);
    trajectory.uuid = newId;
    trajectory.params.waypoints[0].uuid =
        "00000000-0000-4000-8000-000000002102";
    trajectory.params.waypoints[1].uuid =
        "00000000-0000-4000-8000-000000002103";
    auto abandoned = workspaceService->CreateTrajectory(
        otherFiles, newId, wpi::util::json{trajectory}.to_string());
    abandoned.resume();
  });
  executor.RunAll();
  Require(waitFor([&] {
            return std::any_of(
                statuses.begin() + statusBeforeAbandonment, statuses.end(),
                [&](const ServiceStatusEvent& event) {
                  return event.status &&
                         event.status->operationId ==
                             std::string{"trajectory:"} + newId &&
                         event.status->state == ServiceStatusState::failed;
                });
          }),
          "abandoned trajectory operation did not publish terminal failure");
  std::filesystem::remove(root / "new.traj");
  bool retainedAfterCollision = false;
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    retainedAfterCollision = view.snapshot->trajectories.find(newId) != nullptr;
    Require(std::holds_alternative<std::monostate>(service->Retry()),
            "could not retry trajectory creation");
  });
  executor.RunAll();
  Require(retainedAfterCollision && waitFor([&] {
            return checkClean() && std::filesystem::exists(root / "new.traj");
          }),
          "failed creation was not retained and retried");
  std::optional<workspace::WorkspaceOperationResult<DocumentView>> undoCreation;
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->Undo(),
                       [&](auto result) { undoCreation = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] { return undoCreation.has_value(); }) &&
              std::holds_alternative<DocumentView>(*undoCreation) &&
              waitFor(checkClean),
          "could not undo retried trajectory creation");
  executor.Post([&] {
    auto otherFiles = files;
    otherFiles.trajectories.emplace(newId, root / "new.traj");
    const auto view = std::get<DocumentView>(coordinator.GetView());
    auto generated = MakeGeneratedForView(view);
    generated.uuid = newId;
    StartWorkspaceTask(
        executor,
        workspaceService->CreateTrajectory(
            otherFiles, newId, wpi::util::json{generated}.to_string()),
        [&](auto result) {
          generatedCreationRejected =
              std::holds_alternative<workspace::WorkspaceError>(result);
        });
  });
  executor.RunAll();
  Require(waitFor([&] { return generatedCreationRejected; }) &&
              !std::filesystem::exists(root / "new.traj"),
          "workspace created a new file containing unsaved generated output");
  executor.Post([&] {
    Require(!std::get<DocumentView>(coordinator.GetView())
                 .snapshot->trajectories.find(newId),
            "failed trajectory creation changed the document");
  });
  executor.RunAll();
  bool deleted = false;
  bool rejectedMismatchedPath = false;
  bool rejectedStaleDelete = false;
  executor.Post([&] {
    auto otherFiles = files;
    otherFiles.trajectories.at(kTestTrajectoryUuid) = root / "other.traj";
    StartWorkspaceTask(
        executor,
        workspaceService->DeleteTrajectory(otherFiles, kTestTrajectoryUuid),
        [&](auto result) {
          rejectedMismatchedPath =
              std::holds_alternative<workspace::WorkspaceError>(result);
        });
    filesystem.Hold();
    StartWorkspaceTask(
        executor,
        workspaceService->DeleteTrajectory(files, kTestTrajectoryUuid),
        [&](auto result) {
          deleted = std::holds_alternative<std::monostate>(result);
        });
    StartWorkspaceTask(
        executor,
        workspaceService->DeleteTrajectory(files, kTestTrajectoryUuid),
        [&](auto result) {
          const auto* error = std::get_if<workspace::WorkspaceError>(&result);
          rejectedStaleDelete =
              error &&
              error->code == workspace::WorkspaceErrorCode::stale_project;
        });
    auto view = std::get<DocumentView>(coordinator.GetView());
    Require(!view.canEdit, "trajectory file work did not pause document edits");
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "Edited during deletion";
    Require(HasError(coordinator.Commit(std::move(changed), view.revision),
                     CoordinatorErrorCode::file_work_in_progress),
            "document edit was accepted during trajectory file work");
  });
  executor.RunAll();
  Require(rejectedMismatchedPath,
          "workspace accepted a trajectory path outside its current binding");
  Require(!deleted, "queued trajectory deletion ran before earlier file work");
  filesystem.Release();
  Require(waitFor([&] { return deleted && rejectedStaleDelete; }),
          "queued trajectory changes were not revalidated");
  Require(!std::filesystem::exists(trajectoryFile),
          "autosave recreated a trajectory during deletion");
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    Require(!view.snapshot->trajectories.find(kTestTrajectoryUuid),
            "trajectory deletion did not update the document");
  });
  executor.RunAll();
  Require(waitFor(checkClean), "autosave did not resume after deletion");
  Require(!std::filesystem::exists(trajectoryFile),
          "deleted trajectory was recreated by autosave");
  {
    std::ofstream collision{trajectoryFile};
    collision << "unrelated file";
  }
  std::optional<workspace::WorkspaceOperationResult<DocumentView>>
      historyResult;
  const auto statusBeforeFailedUndo = statuses.size();
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->Undo(),
                       [&](auto result) { historyResult = std::move(result); });
    const auto view = std::get<DocumentView>(coordinator.GetView());
    Require(!view.canEdit && !view.canUndo && !view.canRedo,
            "history file work did not expose its temporary edit restriction");
  });
  executor.RunAll();
  Require(
      waitFor([&] {
        return historyResult.has_value() &&
               std::any_of(
                   statuses.begin() + statusBeforeFailedUndo, statuses.end(),
                   [](const auto& event) {
                     return event.status &&
                            event.status->service == ServiceKind::workspace &&
                            event.status->operationId == "history" &&
                            event.status->state == ServiceStatusState::failed;
                   });
      }) &&
          std::holds_alternative<DocumentView>(*historyResult),
      "undo did not report the disk collision separately");
  {
    std::ifstream collision{trajectoryFile};
    const std::string contents{std::istreambuf_iterator<char>{collision},
                               std::istreambuf_iterator<char>{}};
    Require(contents == "unrelated file",
            "undo modified the colliding trajectory file");
  }
  std::filesystem::remove(trajectoryFile);
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    Require(view.snapshot->trajectories.find(kTestTrajectoryUuid),
            "failed undo did not retain the restored trajectory");
    Require(std::holds_alternative<std::monostate>(service->Retry()),
            "could not retry restoring trajectory");
  });
  executor.RunAll();
  Require(waitFor([&] {
            return checkClean() && std::filesystem::exists(trajectoryFile);
          }),
          "retry did not restore the trajectory file and document");
  Require(hasStatus("history", ServiceStatusState::running) &&
              hasStatus("history", ServiceStatusState::succeeded),
          "history file-work availability was not published");
  historyResult.reset();
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->Redo(),
                       [&](auto result) { historyResult = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] {
            return historyResult.has_value() &&
                   !std::filesystem::exists(trajectoryFile);
          }) &&
              std::holds_alternative<DocumentView>(*historyResult) &&
              !std::filesystem::exists(trajectoryFile),
          "redo did not delete the trajectory file and document");
  Require(waitFor(checkClean), "autosave did not resume after redo");

  bool created = false;
  const auto newFile = root / "new.traj";
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    auto content = static_cast<DocumentContent>(*view.snapshot);
    auto trajectory = MakeTestDocument().trajectories.at(kTestTrajectoryUuid);
    trajectory.uuid = newId;
    trajectory.name = "New trajectory";
    content.trajectories = content.trajectories.set(newId, trajectory);
    Require(HasError(coordinator.Commit(std::move(content), view.revision),
                     CoordinatorErrorCode::operation_failed),
            "direct disk-backed trajectory creation was accepted");
    auto target = std::get<std::optional<persistence::DocumentFiles>>(
                      coordinator.GetProjectFiles())
                      .value();
    target.trajectories.emplace(newId, newFile);
    StartWorkspaceTask(
        executor,
        workspaceService->CreateTrajectory(
            target, newId, wpi::util::json{trajectory}.to_string()),
        [&](auto result) {
          created = std::holds_alternative<std::monostate>(result);
        });
  });
  executor.RunAll();
  Require(waitFor([&] { return created && std::filesystem::exists(newFile); }),
          "workspace did not create the trajectory file and document");
  Require(waitFor(checkClean), "created trajectory did not autosave");
  historyResult.reset();
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->Undo(),
                       [&](auto result) { historyResult = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] {
            return historyResult.has_value() &&
                   !std::filesystem::exists(newFile);
          }) &&
              std::holds_alternative<DocumentView>(*historyResult) &&
              !std::filesystem::exists(newFile),
          "undo did not remove the created trajectory");
  historyResult.reset();
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->Redo(),
                       [&](auto result) { historyResult = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] {
            return historyResult.has_value() &&
                   std::filesystem::exists(newFile);
          }) &&
              std::holds_alternative<DocumentView>(*historyResult) &&
              std::filesystem::exists(newFile),
          "redo did not restore the created trajectory");
  Require(waitFor(checkClean), "redone trajectory did not autosave");
  std::optional<OperationResult<std::monostate>> flushResult;
  std::exception_ptr flushError;
  std::optional<coro::task<void>> flushTask;
  executor.Post([&] {
    service->Quiesce();
    const auto view = std::get<DocumentView>(coordinator.GetView());
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "Retry after status failure";
    Require(std::holds_alternative<DocumentView>(
                coordinator.Commit(std::move(changed), view.revision)),
            "could not prepare failed flush");
    executor.FailReservationAfter(1);
    flushTask.emplace(CaptureFlush(*service, flushResult, flushError));
    flushTask->resume();
  });
  executor.RunAll();
  Require(!flushError && flushResult &&
              HasError(*flushResult, CoordinatorErrorCode::operation_failed),
          "flush did not report a status publication failure");
  flushResult.reset();
  executor.Post([&] {
    flushTask.emplace(CaptureFlush(*service, flushResult, flushError));
    flushTask->resume();
  });
  executor.RunAll();
  Require(waitFor([&] { return flushResult.has_value() || flushError; }) &&
              !flushError &&
              std::holds_alternative<std::monostate>(*flushResult) &&
              checkClean(),
          "flush could not retry after status publication failed");
  bool rejectedEarlyJoin = false;
  try {
    filesystem.queue.WaitForWorker();
  } catch (const std::logic_error&) {
    rejectedEarlyJoin = true;
  }
  bool rejectedExecutorJoin = false;
  bool rejectedFlush = false;
  executor.Post([&] {
    Require(
        std::holds_alternative<std::monostate>(workspaceService->Shutdown()),
        "workspace service did not shut down");
    const auto view = std::get<DocumentView>(coordinator.GetView());
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "Flush admission failure";
    Require(std::holds_alternative<DocumentView>(
                coordinator.Commit(std::move(changed), view.revision)),
            "could not prepare flush admission failure");
    filesystem.queue.Shutdown();
    flushTask.emplace(CaptureFlush(*service, flushResult, flushError));
    flushTask->resume();
    try {
      if (flushError) {
        std::rethrow_exception(flushError);
      }
    } catch (const std::logic_error&) {
      rejectedFlush = true;
    }
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "failed flush left persistence service busy");
    try {
      filesystem.queue.WaitForWorker();
    } catch (const std::logic_error&) {
      rejectedExecutorJoin = true;
    }
  });
  executor.RunAll();
  Require(rejectedEarlyJoin && rejectedExecutorJoin && rejectedFlush,
          "persistence worker accepted an unsafe join or failed flush");
  workspaceService->WaitForWorkers();
  workspaceService.reset();
  service.reset();
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(newFile);
  std::filesystem::remove(root / "trajectory.backup");
  std::filesystem::remove(root);
}

Trajectory MakeGeneratedForView(const DocumentView& view) {
  auto generated =
      evaluation::MaterializeTrajectory(*view.snapshot, kTestTrajectoryUuid);
  generated.snapshot = generated.params;
  generated.config = view.snapshot->evaluation.config;
  wpi::math::DifferentialSample start;
  auto end = start;
  end.time = wpi::units::second_t{1};
  generated.output = TrajectoryOutput{};
  generated.output->waypoints = {wpi::units::second_t{0},
                                 wpi::units::second_t{1}};
  generated.output->intervals = {1};
  generated.output->splits = {0};
  generated.output->trajectory =
      std::optional<wpi::math::DifferentialTrajectory>{
          wpi::math::DifferentialTrajectory{std::vector{start, end}}};
  return generated;
}

void TestInMemoryProjectAndFirstSave() {
  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-memory-project-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  initial.project.variablesFile = "variables.chex";
  ManualExecutor executor;
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  std::unique_ptr<workspace::WorkspaceService> workspaceService;
  std::unique_ptr<persistence::PersistenceService> persistenceService;
  std::vector<ServiceStatusEvent> statuses;
  executor.Post([&] {
    const auto previous = std::get<DocumentView>(coordinator.GetView());
    Require(std::holds_alternative<DocumentView>(coordinator.ReplaceProject(
                initial, persistence::SerializeDocument(*previous.snapshot),
                previous.projectToken)),
            "could not establish a previous saved project");
    workspaceService = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    persistenceService = std::make_unique<persistence::PersistenceService>(
        coordinator, executor, filesystem.queue);
  });
  executor.RunAll();
  std::optional<workspace::WorkspaceOperationResult<std::monostate>>
      closeResult;
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->CloseProject(),
                       [&](auto result) { closeResult = std::move(result); });
  });
  executor.RunAll();
  Require(closeResult &&
              std::get_if<workspace::WorkspaceError>(&*closeResult) &&
              std::get<workspace::WorkspaceError>(*closeResult).code ==
                  workspace::WorkspaceErrorCode::unsaved_changes,
          "unbound project with a clean baseline closed without discard");
  closeResult.reset();
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->CloseProject(true),
                       [&](auto result) { closeResult = std::move(result); });
  });
  executor.RunAll();
  Require(closeResult && std::holds_alternative<std::monostate>(*closeResult),
          "could not close the initial project");
  executor.Post([&] {
    {
      auto result = workspaceService->CreateInMemoryProject(initial);
      auto view = std::get<DocumentView>(result);
      coordinator.SubscribeStatus(
          [&](const ServiceStatusEvent& event) { statuses.push_back(event); });
      Require(view.dirty.project && view.dirty.variables &&
                  view.dirty.trajectories.at(kTestTrajectoryUuid),
              "in-memory project was incorrectly marked saved");
      Require(!std::get<std::optional<persistence::DocumentFiles>>(
                  coordinator.GetProjectFiles()),
              "in-memory project unexpectedly has file bindings");
      Require(HasError(persistenceService->Bind(files, view.projectToken),
                       CoordinatorErrorCode::operation_failed),
              "persistence accepted bindings for an in-memory project");
      const auto generated = coordinator.CommitGeneratedTrajectory(
          MakeGeneratedForView(view), view.projectToken);
      const auto& submitted = std::get<DocumentView>(generated);
      Require(submitted.snapshot->trajectories.at(kTestTrajectoryUuid)
                      .output.has_value(),
              "in-memory generation was not accepted");
    }
  });
  executor.RunAll();
  closeResult.reset();
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->CloseProject(),
                       [&](auto result) { closeResult = std::move(result); });
  });
  executor.RunAll();
  Require(closeResult &&
              std::get_if<workspace::WorkspaceError>(&*closeResult) &&
              std::get<workspace::WorkspaceError>(*closeResult).code ==
                  workspace::WorkspaceErrorCode::unsaved_changes,
          "in-memory project closed without explicit discard");
  Require(!std::filesystem::exists(root),
          "creating an in-memory project touched the filesystem");

  Require(std::filesystem::create_directory(root),
          "in-memory project test directory already exists");
  {
    std::ofstream existing{files.project};
    existing << "existing project";
    Require(static_cast<bool>(existing), "could not create collision fixture");
  }
  std::optional<workspace::WorkspaceOperationResult<DocumentView>> saveResult;
  const auto statusBeforeAdmission = statuses.size();
  executor.Post([&] {
    executor.FailReservationAfter(1);
    StartWorkspaceTask(executor, workspaceService->SaveInMemoryProject(files),
                       [&](auto result) { saveResult = std::move(result); });
  });
  executor.RunAll();
  Require(saveResult &&
              std::holds_alternative<workspace::WorkspaceError>(*saveResult) &&
              std::any_of(
                  statuses.begin() + statusBeforeAdmission, statuses.end(),
                  [](const ServiceStatusEvent& event) {
                    return event.status &&
                           event.status->operationId == "first-save" &&
                           event.status->state == ServiceStatusState::failed;
                  }),
          "first-save admission failure did not publish failure");
  saveResult.reset();
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->SaveInMemoryProject(files),
                       [&](auto result) { saveResult = std::move(result); });
  });
  const auto waitFor = [&](const auto& predicate) {
    for (int i = 0; i < 3000 && !predicate(); ++i) {
      executor.RunAll();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    executor.RunAll();
    return predicate();
  };
  Require(waitFor([&] { return saveResult.has_value(); }),
          "colliding first save did not complete");
  Require(std::holds_alternative<workspace::WorkspaceError>(*saveResult) &&
              !std::filesystem::exists(files.variables),
          "first save overwrote an existing project");
  {
    std::ifstream existing{files.project};
    const std::string content{std::istreambuf_iterator<char>{existing},
                              std::istreambuf_iterator<char>{}};
    Require(content == "existing project",
            "first save changed the existing project file");
  }
  const auto statusCount = statuses.size();
  executor.Post([&] {
    auto abandoned = workspaceService->SaveInMemoryProject(files);
    abandoned.resume();
  });
  Require(waitFor([&] {
            return std::any_of(
                statuses.begin() + statusCount, statuses.end(),
                [](const ServiceStatusEvent& event) {
                  return event.status &&
                         event.status->operationId == "first-save" &&
                         event.status->state == ServiceStatusState::failed;
                });
          }),
          "abandoned first save did not publish its terminal status");
  std::filesystem::remove(files.project);
  saveResult.reset();
  std::optional<workspace::WorkspaceOperationResult<DocumentView>>
      duplicateSaveResult;
  persistence::DocumentFiles duplicateFiles{
      root / "duplicate.chor",
      {{kTestTrajectoryUuid, root / "duplicate.traj"}},
      root / "duplicate.chex"};

  executor.Post([&] {
    Require(!std::get<std::optional<persistence::DocumentFiles>>(
                coordinator.GetProjectFiles()),
            "failed first save bound the project");
    auto view = std::get<DocumentView>(coordinator.GetView());
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    auto added = changed.trajectories.at(kTestTrajectoryUuid);
    added.uuid = "00000000-0000-4000-8000-000000002101";
    added.name = "Recovered";
    added.config.reset();
    added.snapshot.reset();
    added.output.reset();
    added.params.waypoints[0].uuid = "00000000-0000-4000-8000-000000002102";
    added.params.waypoints[1].uuid = "00000000-0000-4000-8000-000000002103";
    changed.trajectories = changed.trajectories.set(added.uuid, added);
    auto addedResult = coordinator.Commit(std::move(changed), view.revision);
    if (const auto* error = std::get_if<CoordinatorError>(&addedResult)) {
      throw std::runtime_error("adding an in-memory trajectory failed: " +
                               error->message);
    }
    view = std::get<DocumentView>(std::move(addedResult));
    changed = static_cast<DocumentContent>(*view.snapshot);
    changed.trajectories = changed.trajectories.erase(added.uuid);
    view = std::get<DocumentView>(
        coordinator.Commit(std::move(changed), view.revision));
    StartWorkspaceTask(executor, workspaceService->SaveInMemoryProject(files),
                       [&](auto result) { saveResult = std::move(result); });
    StartWorkspaceTask(
        executor, workspaceService->SaveInMemoryProject(duplicateFiles),
        [&](auto result) { duplicateSaveResult = std::move(result); });
    view = std::get<DocumentView>(coordinator.GetView());
    Require(!view.canUndo && !view.canRedo && !view.canChangeTrajectorySet,
            "first-save restrictions were not reflected in the document view");
    auto removed = static_cast<DocumentContent>(*view.snapshot);
    removed.trajectories = removed.trajectories.erase(kTestTrajectoryUuid);
    Require(HasError(coordinator.Commit(std::move(removed), view.revision),
                     CoordinatorErrorCode::file_work_in_progress) &&
                HasError(coordinator.Undo(),
                         CoordinatorErrorCode::file_work_in_progress),
            "first save allowed trajectory mappings to change");
    auto generated = MakeGeneratedForView(view);
    generated.output->waypoints.back() = wpi::units::second_t{0.5};
    const auto submission = std::get<DocumentView>(
        coordinator.CommitGeneratedTrajectory(std::move(generated),
                                              view.projectToken));
    Require(submission.snapshot->trajectories.at(kTestTrajectoryUuid)
                .output.has_value(),
            "generation was blocked during an in-memory first save");
    view = submission;
    changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "Edited during first save";
    Require(std::holds_alternative<DocumentView>(
                coordinator.Commit(std::move(changed), view.revision)),
            "edit during first save failed");
  });
  executor.RunAll();
  Require(waitFor([&] { return saveResult.has_value(); }) &&
              std::holds_alternative<DocumentView>(*saveResult),
          "first save did not create and bind project files");
  Require(waitFor([&] { return duplicateSaveResult.has_value(); }),
          "queued duplicate first save did not complete");
  const auto* duplicateSaveError =
      std::get_if<workspace::WorkspaceError>(&*duplicateSaveResult);
  Require(duplicateSaveError &&
              duplicateSaveError->code ==
                  workspace::WorkspaceErrorCode::stale_project &&
              !std::filesystem::exists(duplicateFiles.project) &&
              !std::filesystem::exists(duplicateFiles.variables) &&
              !std::filesystem::exists(
                  duplicateFiles.trajectories.at(kTestTrajectoryUuid)),
          "stale queued first save touched the filesystem");
  Require(std::any_of(statuses.begin(), statuses.end(),
                      [](const auto& event) {
                        return event.status &&
                               event.status->operationId == "first-save" &&
                               event.status->state ==
                                   ServiceStatusState::running;
                      }) &&
              std::any_of(statuses.begin(), statuses.end(),
                          [](const auto& event) {
                            return event.status &&
                                   event.status->operationId == "first-save" &&
                                   event.status->state ==
                                       ServiceStatusState::succeeded;
                          }),
          "first-save availability changes were not published");
  bool clean = false;
  Require(waitFor([&] {
            executor.Post([&] {
              const auto view = std::get<DocumentView>(coordinator.GetView());
              clean = !view.dirty.project && !view.dirty.variables &&
                      !view.dirty.trajectories.at(kTestTrajectoryUuid);
            });
            executor.RunAll();
            return clean;
          }),
          "autosave did not persist the edit made during first save");
  const auto saved =
      persistence::DeserializeDocument(persistence::ReadDocumentFiles(files));
  Require(
      saved.project.name == "Edited during first save" &&
          saved.trajectories.at(kTestTrajectoryUuid).output &&
          saved.trajectories.at(kTestTrajectoryUuid).output->waypoints.back() ==
              wpi::units::second_t{0.5},
      "first save lost the edit or in-memory generated output");
  const auto recoveredFile = root / "Recovered.traj";
  auto historyStep = [&](bool redo) {
    std::optional<workspace::WorkspaceOperationResult<DocumentView>> history;
    executor.Post([&] {
      if (redo) {
        StartWorkspaceTask(executor, workspaceService->Redo(),
                           [&](auto result) { history = std::move(result); });
      } else {
        StartWorkspaceTask(executor, workspaceService->Undo(),
                           [&](auto result) { history = std::move(result); });
      }
    });
    executor.RunAll();
    Require(waitFor([&] { return history.has_value(); }) &&
                std::holds_alternative<DocumentView>(*history),
            "could not apply in-memory history after first save");
    Require(waitFor([&] {
              executor.Post([&] {
                const auto view = std::get<DocumentView>(coordinator.GetView());
                clean = !view.dirty.project && !view.dirty.variables &&
                        std::none_of(
                            view.dirty.trajectories.begin(),
                            view.dirty.trajectories.end(),
                            [](const auto& entry) { return entry.second; });
              });
              executor.RunAll();
              return clean;
            }),
            "history change did not finish autosaving");
  };
  historyStep(false);
  historyStep(false);
  historyStep(false);
  Require(std::filesystem::exists(recoveredFile),
          "pre-save history did not use the trajectory name as its path");
  historyStep(true);
  Require(!std::filesystem::exists(recoveredFile),
          "redo did not remove the pre-save history trajectory file");
  closeResult.reset();
  executor.Post([&] {
    StartWorkspaceTask(executor, workspaceService->CloseProject(),
                       [&](auto result) { closeResult = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] { return closeResult.has_value(); }) &&
              std::holds_alternative<std::monostate>(*closeResult),
          "saved project could not be closed");
  executor.Post([&] {
    Require(
        std::holds_alternative<std::monostate>(workspaceService->Shutdown()),
        "workspace did not shut down");
    Require(
        std::holds_alternative<std::monostate>(persistenceService->Shutdown()),
        "persistence did not shut down");
  });
  executor.RunAll();
  workspaceService->WaitForWorkers();
  workspaceService.reset();
  persistenceService.reset();
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(root);
}

void BindTestProject(DocumentCoordinator& coordinator, ProjectToken token) {
  persistence::DocumentFiles files{
      "project.chor", {{kTestTrajectoryUuid, "route.traj"}}, "variables.chex"};
  Require(std::holds_alternative<std::monostate>(
              coordinator.SetProjectFiles(std::move(files), token)),
          "could not bind generated-result test project");
}

void TestGeneratedResultWithUnsavedInputsAndFileWork() {
  ManualExecutor executor;
  auto initial = MakeTestDocument();
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  executor.Post([&] {
    auto view = std::get<DocumentView>(coordinator.GetView());
    const auto baseline = persistence::SerializeDocument(*view.snapshot);
    view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, baseline, view.projectToken));
    BindTestProject(coordinator, view.projectToken);
    coordinator.AttachFilesystemQueue(filesystem.queue);
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.variablesSource += "\n";
    view = std::get<DocumentView>(
        coordinator.Commit(std::move(changed), view.revision));
    auto stale = MakeGeneratedForView(view);
    auto direct = static_cast<DocumentContent>(*view.snapshot);
    direct.trajectories = direct.trajectories.set(kTestTrajectoryUuid, stale);
    Require(HasError(coordinator.Commit(std::move(direct), view.revision),
                     CoordinatorErrorCode::operation_failed),
            "ordinary edits must not inject generated output");
    filesystem.Hold();
    view = std::get<DocumentView>(coordinator.CommitGeneratedTrajectory(
        MakeGeneratedForView(view), view.projectToken));
    Require(view.snapshot->trajectories.at(kTestTrajectoryUuid).output &&
                view.dirty.variables &&
                view.dirty.trajectories.at(kTestTrajectoryUuid),
            "generated result was not accepted with unsaved inputs and file work");
    changed = static_cast<DocumentContent>(*view.snapshot);
    auto trajectory = changed.trajectories.at(kTestTrajectoryUuid);
    trajectory.params.waypoints.front().pose.source = "Pose(4 m, 0 m, 0 rad)";
    changed.trajectories =
        changed.trajectories.set(kTestTrajectoryUuid, trajectory);
    view = std::get<DocumentView>(
        coordinator.Commit(std::move(changed), view.revision));
    Require(HasError(coordinator.CommitGeneratedTrajectory(std::move(stale),
                                                            view.projectToken),
                     CoordinatorErrorCode::operation_failed),
            "stale generation was accepted");
    auto newer = MakeGeneratedForView(view);
    newer.output->waypoints.back() = wpi::units::second_t{0.5};
    view = std::get<DocumentView>(coordinator.CommitGeneratedTrajectory(
        std::move(newer), view.projectToken));
    Require(view.snapshot->trajectories.at(kTestTrajectoryUuid)
                    .output->waypoints.back() == wpi::units::second_t{0.5},
            "later valid generated output was not accepted");
  });
  executor.RunAll();
  filesystem.Release();
  executor.RunAll();
}

void TestCompletedStatusRetention() {
  ManualExecutor executor;
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  std::optional<ServiceStatusSubscription> subscription;
  bool allPublished = true;
  constexpr std::size_t kCompletedCount = 105;
  executor.Post([&] {
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    auto active =
        coordinator.PublishStatus({ServiceKind::generation, "active",
                                   ServiceStatusState::running, 0.3, "running"},
                                  token);
    allPublished =
        std::holds_alternative<std::monostate>(active) && allPublished;
    for (std::size_t i = 0; i < kCompletedCount; ++i) {
      auto completed = coordinator.PublishStatus(
          {ServiceKind::generation, "completed-" + std::to_string(i),
           ServiceStatusState::succeeded, 1.0, "done"},
          token);
      allPublished =
          std::holds_alternative<std::monostate>(completed) && allPublished;
    }
    subscription = coordinator.SubscribeStatus([](const auto&) {});
  });
  executor.RunAll();

  Require(allPublished && subscription.has_value(),
          "coordinator rejected a valid status update");
  const auto& statuses = subscription->initialStatus.statuses;
  const auto hasOperation = [&statuses](const std::string& operationId) {
    return std::any_of(statuses.begin(), statuses.end(),
                       [&operationId](const ServiceStatus& status) {
                         return status.operationId == operationId;
                       });
  };
  Require(statuses.size() == kCompletedCount + 1 && hasOperation("active") &&
              hasOperation("completed-0") && hasOperation("completed-104"),
          "completed status was lost before the project closed");
}

}  // namespace

int main() {
  try {
    TestServiceOperations();
    TestAsyncTaskScope();
    TestAbandonedScopeJoin();
    TestScopedExecutorDispatch();
    TestExecutorDispatchAbandonedTask();
    TestCallbackAwaiterInlineAndRegistrationFailure();
    TestCallbackAwaiterCancellationAndRaces();
    TestCallbackAwaiterAbandonedTask();
    TestCallbackAwaiterReservedDelivery();
    TestCallbackReservationFailure();
    TestLogicalFileActors();
    TestLogicalFileAdmissionAndClose();
    TestFileActorBatchAdmissionWindow();
    TestFileWorkLifecycleBarrier();
    TestFilesystemAdmissionLimit();
    TestWorkspaceAllowsUnrelatedFileWork();
    TestStructuralIntentsAndFileAdmission();
    TestCoroutineQueueLifecycle();
    TestCoroutineQueueDeferredOrdering();
    TestCoroutineQueueDeferredPostFailure();
    TestCoroutineQueueCallbackOrdering();
    TestFilesystemQueueRetainedOwner();
    TestFilesystemQueuePhases();
    TestFilesystemReservedCompletion();
    TestConcurrentRevisionGuard();
    TestConsistentViewsAndOrderedNotifications();
    TestShutdownRejectsQueuedNotifications();
    TestUndoRedoViews();
    TestExecutorContextRequired();
    TestProjectTokenRejectsStaleResults();
    TestStatusSequenceAndSubscriptionSnapshot();
    TestProjectLifecycleAdvancesToken();
    TestSaveCompletionGuards();
    TestQuiescedChangesAllowSaveCompletion();
    TestFileWorkGuardsProjectLifetime();
    TestFileWorkCompletionOrdering();
    TestIndependentPersistenceAndUndo();
    TestPendingDeletionRevalidatedAfterWorkspace();
    TestAutosaveRetriesAdmission();
    TestAutosaveBacklogDoesNotRetryIoFailure();
    TestPersistenceService();
    TestInMemoryProjectAndFirstSave();
    TestGeneratedResultWithUnsavedInputsAndFileWork();
    TestWorkspaceServiceLifecycle();
    TestWorkspaceCreatedAfterClose();
    TestTrajectoryCompletionAfterCommitFailure();
    TestRejectedTrajectoryChangeDoesNotWrite();
    TestWorkspaceDeletionAllowsProjectSave();
    TestWorkspaceDeletionWaitsOnlyForAffectedFile();
    TestWorkspaceCreateWaitsForPendingDeletions();
    TestFailedTrajectoryDeletionRetryAndUndo();
    TestProjectTransitionWaitsForAcceptedSaves(false, false);
    TestProjectTransitionWaitsForAcceptedSaves(true, false);
    TestProjectTransitionWaitsForAcceptedSaves(true, true);
    TestConcurrentCloseRejectsStaleProject();
    TestAbandonedTransitionRemainsExclusive();
    TestAbandonedTransitionFailureReported(false);
    TestAbandonedTransitionFailureReported(true);
    TestAbandonedTransitionRetries(false);
    TestAbandonedTransitionRetries(true);
    TestWorkspaceDestructionDrainsQueuedWork();
    TestCompletedStatusRetention();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
