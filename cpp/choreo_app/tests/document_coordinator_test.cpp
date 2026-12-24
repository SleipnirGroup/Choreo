// Copyright (c) Choreo contributors

#include "choreo/document/document_coordinator.hpp"

#include <algorithm>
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
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "choreo/document/document_workspace.hpp"
#include "choreo/document/evaluation.hpp"
#include "choreo/document/filesystem_queue.hpp"
#include "choreo/document/persistence_service.hpp"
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
  void Post(Task task) override {
    std::lock_guard lock{mutex_};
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
    tasks_.push_back(std::move(task));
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

  bool RunOne() {
    Task task;
    {
      std::lock_guard lock{mutex_};
      if (tasks_.empty()) {
        return false;
      }
      task = std::move(tasks_.front());
      tasks_.pop_front();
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
    return true;
  }

  void RunAll() {
    while (RunOne()) {
    }
  }

 private:
  std::mutex mutex_;
  std::deque<Task> tasks_;
  std::optional<std::size_t> executorPostsBeforeFailure_;
  std::size_t executorPostsToFail_ = 0;
  static thread_local const ManualExecutor* current_;
};

thread_local const ManualExecutor* ManualExecutor::current_ = nullptr;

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
  std::optional<OperationResult<GeneratedTrajectorySubmission>> lateGeneration;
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
  std::optional<OperationResult<GeneratedTrajectorySubmission>> staleGeneration;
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

  std::optional<OperationResult<GeneratedTrajectorySubmission>>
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
    advancedToken = coordinator.AdvanceProjectEpoch(token);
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
  Require(
      originalToken && events.size() == 2 && events[0].sequence == 2 &&
          events[0].kind == ServiceStatusEvent::Kind::updated &&
          events[0].status && events[0].status->progress == 0.4 &&
          events[0].projectToken == *originalToken && events[1].sequence == 3 &&
          events[1].kind == ServiceStatusEvent::Kind::reset &&
          !events[1].status && events[1].projectToken != events[0].projectToken,
      "status events did not sequence independently or reset on epoch change");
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
    (*workspace)
        ->CloseProject(
            [&](workspace::WorkspaceOperationResult<std::monostate> result) {
              closeResult = std::move(result);
            },
            true);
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
    (*workspace)
        ->CreateProject(
            files, serialized,
            [&](workspace::WorkspaceOperationResult<DocumentView> result) {
              openResult = std::move(result);
            });
    (*workspace)->CreateProject(duplicateFiles, serialized, [&](auto result) {
      duplicateCreateResult = std::move(result);
    });
  });
  for (int i = 0; i < 3000 && (!openResult || !duplicateCreateResult); ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  Require(openResult && std::holds_alternative<DocumentView>(*openResult),
          "workspace service did not create and open a project");
  const auto* duplicateCreateError =
      duplicateCreateResult
          ? std::get_if<workspace::WorkspaceError>(&*duplicateCreateResult)
          : nullptr;
  Require(duplicateCreateError &&
              duplicateCreateError->code ==
                  workspace::WorkspaceErrorCode::stale_project &&
              !std::filesystem::exists(duplicateFiles.project) &&
              !std::filesystem::exists(duplicateFiles.variables) &&
              !std::filesystem::exists(
                  duplicateFiles.trajectories.at(kTestTrajectoryUuid)),
          "stale queued project creation touched the filesystem");
  auto openedRevision = std::get<DocumentView>(*openResult).revision;

  std::optional<workspace::WorkspaceOperationResult<DocumentView>> busyReload;
  std::optional<workspace::WorkspaceOperationResult<std::monostate>> busyClose;
  executor.Post([&] {
    filesystem.Hold();
    (*workspace)->ReloadProject(files, [&](auto result) {
      busyReload = std::move(result);
    });
    (*workspace)->CloseProject([&](auto result) {
      busyClose = std::move(result);
    });
  });
  executor.RunAll();
  Require(!busyReload && busyClose &&
              std::holds_alternative<workspace::WorkspaceError>(*busyClose),
          "workspace lifecycle did not queue reload and reject close");
  filesystem.Release();
  for (int i = 0; i < 3000 && !busyReload; ++i) {
    executor.RunAll();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  executor.RunAll();
  Require(busyReload && std::holds_alternative<DocumentView>(*busyReload),
          "queued workspace reload did not complete");
  openedRevision = std::get<DocumentView>(*busyReload).revision;

  auto changed = static_cast<DocumentContent>(MakeTestDocument());
  changed.project.name = "Unsaved";
  std::optional<OperationResult<DocumentView>> editResult;
  executor.Post([&] {
    editResult = coordinator.Commit(std::move(changed), openedRevision);
  });
  executor.RunAll();
  Require(editResult && std::holds_alternative<DocumentView>(*editResult),
          "workspace setup edit failed");

  std::optional<workspace::WorkspaceOperationResult<std::monostate>> dirtyClose;
  executor.Post([&] {
    (*workspace)->CloseProject([&](auto result) {
      dirtyClose = std::move(result);
    });
  });
  executor.RunAll();
  Require(dirtyClose && std::get_if<workspace::WorkspaceError>(&*dirtyClose) &&
              std::get<workspace::WorkspaceError>(*dirtyClose).code ==
                  workspace::WorkspaceErrorCode::unsaved_changes,
          "workspace close discarded unsaved changes without permission");

  std::optional<workspace::WorkspaceOperationResult<DocumentView>>
      replaceResult;
  executor.Post([&] {
    (*workspace)
        ->ReplaceProject(
            files,
            [&](workspace::WorkspaceOperationResult<DocumentView> result) {
              replaceResult = std::move(result);
            });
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
    service->OpenProject(files, [&](auto value) { result = std::move(value); });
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
    service->CreateInMemoryProject(MakeTestDocument(), [&](auto opened) {
      Require(std::holds_alternative<DocumentView>(opened),
              "could not open in-memory project");
    });
    const auto token =
        std::get<DocumentView>(coordinator.GetView()).projectToken;
    Require(
        std::holds_alternative<ProjectToken>(coordinator.CloseProject(token)),
        "could not close project directly");
    service->CreateInMemoryProject(MakeTestDocument(), [&](auto opened) {
      Require(std::holds_alternative<DocumentView>(opened),
              "workspace did not refresh the coordinator lifecycle");
    });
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
    service->OpenProject(files,
                         [&](auto result) { opened = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] { return opened.has_value(); }) &&
              std::holds_alternative<DocumentView>(*opened),
          "could not open trajectory completion project");

  std::optional<workspace::WorkspaceOperationResult<std::monostate>> result;
  executor.Post([&] {
    service->DeleteTrajectory(files, kTestTrajectoryUuid,
                              [&](auto value) { result = std::move(value); });
    executor.FailExecutorPostAfter(1);
  });
  executor.RunAll();
  Require(waitFor([&] { return result.has_value(); }) &&
              std::holds_alternative<workspace::WorkspaceError>(*result),
          "post-commit failure was not reported");
  bool consistent = false;
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    const auto binding = std::get<std::optional<persistence::DocumentFiles>>(
        coordinator.GetProjectFiles());
    consistent = !view.snapshot->trajectories.find(kTestTrajectoryUuid) &&
                 binding &&
                 !binding->trajectories.contains(kTestTrajectoryUuid);
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "workspace did not shut down");
  });
  executor.RunAll();
  service->WaitForWorkers();
  Require(consistent && !std::filesystem::exists(
                            files.trajectories.at(kTestTrajectoryUuid)),
          "post-commit failure rolled back files or lost file bindings");
  service.reset();
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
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
    service->CloseProject(
        [&](auto closed) {
          Require(std::holds_alternative<std::monostate>(closed),
                  "could not close initial project");
        },
        true);
    filesystem.Hold();
    service->OpenProject(missingProject,
                         [&](auto opened) { result = std::move(opened); });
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
  const auto beforeGeneration = readTrajectory();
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
  bool generationPending = false;
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    const auto result = coordinator.CommitGeneratedTrajectory(
        MakeGeneratedForView(view), view.projectToken);
    const auto* submitted = std::get_if<GeneratedTrajectorySubmission>(&result);
    generationPending = submitted && submitted->pending;
  });
  executor.RunAll();
  Require(generationPending && readTrajectory() == beforeGeneration,
          "generated output reached disk while inputs were unsaved");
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
      "saved inputs did not release and persist the generated result");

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
  executor.Post([&] {
    Require(std::holds_alternative<std::monostate>(service->Retry()),
            "could not retry the new trajectory");
  });
  executor.RunAll();
  Require(waitFor(checkClean), "new trajectory retry did not save the file");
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
  executor.Post([&] {
    workspaceService = std::make_unique<workspace::WorkspaceService>(
        coordinator, executor, filesystem.queue);
    auto otherFiles = files;
    otherFiles.trajectories.emplace(newId, root / "new.traj");
    const auto view = std::get<DocumentView>(coordinator.GetView());
    auto generated = MakeGeneratedForView(view);
    generated.uuid = newId;
    workspaceService->CreateTrajectory(
        otherFiles, newId, wpi::util::json{generated}.to_string(),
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
    workspaceService->DeleteTrajectory(
        otherFiles, kTestTrajectoryUuid, [&](auto result) {
          rejectedMismatchedPath =
              std::holds_alternative<workspace::WorkspaceError>(result);
        });
    filesystem.Hold();
    workspaceService->DeleteTrajectory(
        files, kTestTrajectoryUuid, [&](auto result) {
          deleted = std::holds_alternative<std::monostate>(result);
        });
    workspaceService->DeleteTrajectory(
        files, kTestTrajectoryUuid, [&](auto result) {
          const auto* error = std::get_if<workspace::WorkspaceError>(&result);
          rejectedStaleDelete =
              error &&
              error->code == workspace::WorkspaceErrorCode::stale_project;
        });
    auto view = std::get<DocumentView>(coordinator.GetView());
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "Edited during deletion";
    static_cast<void>(coordinator.Commit(std::move(changed), view.revision));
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
  executor.Post([&] {
    workspaceService->Undo(
        [&](auto result) { historyResult = std::move(result); });
    const auto view = std::get<DocumentView>(coordinator.GetView());
    Require(!view.canEdit && !view.canUndo && !view.canRedo,
            "history file work did not expose its temporary edit restriction");
  });
  executor.RunAll();
  Require(waitFor([&] { return historyResult.has_value(); }) &&
              std::holds_alternative<workspace::WorkspaceError>(*historyResult),
          "undo overwrote an unrelated trajectory file");
  {
    std::ifstream collision{trajectoryFile};
    const std::string contents{std::istreambuf_iterator<char>{collision},
                               std::istreambuf_iterator<char>{}};
    Require(contents == "unrelated file",
            "undo modified the colliding trajectory file");
  }
  std::filesystem::remove(trajectoryFile);
  historyResult.reset();
  executor.Post([&] {
    workspaceService->Undo(
        [&](auto result) { historyResult = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] { return historyResult.has_value(); }) &&
              std::holds_alternative<DocumentView>(*historyResult) &&
              std::filesystem::exists(trajectoryFile),
          "undo did not restore the trajectory file and document");
  Require(waitFor(checkClean), "restored trajectory did not autosave");
  Require(hasStatus("history", ServiceStatusState::running) &&
              hasStatus("history", ServiceStatusState::succeeded),
          "history file-work availability was not published");
  historyResult.reset();
  executor.Post([&] {
    workspaceService->Redo(
        [&](auto result) { historyResult = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] { return historyResult.has_value(); }) &&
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
    workspaceService->CreateTrajectory(
        target, newId, wpi::util::json{trajectory}.to_string(),
        [&](auto result) {
          created = std::holds_alternative<std::monostate>(result);
        });
  });
  executor.RunAll();
  Require(waitFor([&] { return created; }) && std::filesystem::exists(newFile),
          "workspace did not create the trajectory file and document");
  Require(waitFor(checkClean), "created trajectory did not autosave");
  historyResult.reset();
  executor.Post([&] {
    workspaceService->Undo(
        [&](auto result) { historyResult = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] { return historyResult.has_value(); }) &&
              std::holds_alternative<DocumentView>(*historyResult) &&
              !std::filesystem::exists(newFile),
          "undo did not remove the created trajectory");
  historyResult.reset();
  executor.Post([&] {
    workspaceService->Redo(
        [&](auto result) { historyResult = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] { return historyResult.has_value(); }) &&
              std::holds_alternative<DocumentView>(*historyResult) &&
              std::filesystem::exists(newFile),
          "redo did not restore the created trajectory");
  Require(waitFor(checkClean), "redone trajectory did not autosave");
  std::optional<OperationResult<std::monostate>> flushResult;
  executor.Post([&] {
    service->Quiesce();
    const auto view = std::get<DocumentView>(coordinator.GetView());
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.project.name = "Retry after status failure";
    Require(std::holds_alternative<DocumentView>(
                coordinator.Commit(std::move(changed), view.revision)),
            "could not prepare failed flush");
    executor.FailNextExecutorPosts(2);
    service->Flush([&](auto result) { flushResult = std::move(result); });
  });
  executor.RunAll();
  Require(flushResult &&
              HasError(*flushResult, CoordinatorErrorCode::operation_failed),
          "flush did not report a status publication failure");
  flushResult.reset();
  executor.Post([&] {
    service->Flush([&](auto result) { flushResult = std::move(result); });
  });
  executor.RunAll();
  Require(waitFor([&] { return flushResult.has_value(); }) &&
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
  executor.Post([&] {
    Require(
        std::holds_alternative<std::monostate>(workspaceService->Shutdown()),
        "workspace service did not shut down");
    Require(std::holds_alternative<std::monostate>(service->Shutdown()),
            "persistence service did not shut down");
    try {
      filesystem.queue.WaitForWorker();
    } catch (const std::logic_error&) {
      rejectedExecutorJoin = true;
    }
  });
  executor.RunAll();
  Require(rejectedEarlyJoin && rejectedExecutorJoin,
          "persistence worker accepted an unsafe join");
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
    workspaceService->CloseProject([&](auto result) {
      const auto* error = std::get_if<workspace::WorkspaceError>(&result);
      Require(error &&
                  error->code == workspace::WorkspaceErrorCode::unsaved_changes,
              "unbound project with a clean baseline closed without discard");
    });
    workspaceService->CloseProject(
        [&](auto result) {
          Require(std::holds_alternative<std::monostate>(result),
                  "could not close the initial project");
        },
        true);
    workspaceService->CreateInMemoryProject(initial, [&](auto result) {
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
      const auto& submitted =
          std::get<GeneratedTrajectorySubmission>(generated);
      Require(!submitted.pending &&
                  submitted.view.snapshot->trajectories.at(kTestTrajectoryUuid)
                      .output.has_value(),
              "in-memory generation was not accepted");
    });
    workspaceService->CloseProject([&](auto result) {
      const auto* error = std::get_if<workspace::WorkspaceError>(&result);
      Require(error &&
                  error->code == workspace::WorkspaceErrorCode::unsaved_changes,
              "in-memory project closed without explicit discard");
    });
  });
  executor.RunAll();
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
  executor.Post([&] {
    workspaceService->SaveInMemoryProject(
        files, [&](auto result) { saveResult = std::move(result); });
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
    workspaceService->SaveInMemoryProject(
        files, [&](auto result) { saveResult = std::move(result); });
    workspaceService->SaveInMemoryProject(duplicateFiles, [&](auto result) {
      duplicateSaveResult = std::move(result);
    });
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
    const auto submission = std::get<GeneratedTrajectorySubmission>(
        coordinator.CommitGeneratedTrajectory(std::move(generated),
                                              view.projectToken));
    Require(!submission.pending,
            "generation was blocked during an in-memory first save");
    view = submission.view;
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
        workspaceService->Redo(
            [&](auto result) { history = std::move(result); });
      } else {
        workspaceService->Undo(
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
  executor.Post([&] {
    workspaceService->CloseProject([&](auto result) {
      Require(std::holds_alternative<std::monostate>(result),
              "saved project could not be closed");
    });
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

void TestGeneratedResultWaitsForSavedInputs() {
  for (const bool changeInputs : {false, true}) {
    ManualExecutor executor;
    auto initial = MakeTestDocument();
    DocumentCoordinator coordinator{initial, executor};
    bool pending = false;
    bool rejectedDirect = false;
    bool blockedAfterFailure = false;
    bool accepted = false;
    bool failedStatus = false;
    executor.Post([&] {
      auto view = std::get<DocumentView>(coordinator.GetView());
      const auto baseline = persistence::SerializeDocument(*view.snapshot);
      view = std::get<DocumentView>(
          coordinator.ReplaceProject(initial, baseline, view.projectToken));
      BindTestProject(coordinator, view.projectToken);
      coordinator.SubscribeStatus([&](const ServiceStatusEvent& event) {
        if (event.status &&
            event.status->operationId ==
                std::string{"pending:"} + kTestTrajectoryUuid &&
            event.status->state == ServiceStatusState::failed) {
          failedStatus = true;
        }
      });
      auto changed = static_cast<DocumentContent>(*view.snapshot);
      changed.variablesSource += "\n";
      view = std::get<DocumentView>(
          coordinator.Commit(std::move(changed), view.revision));
      auto direct = static_cast<DocumentContent>(*view.snapshot);
      direct.trajectories = direct.trajectories.set(kTestTrajectoryUuid,
                                                    MakeGeneratedForView(view));
      rejectedDirect =
          HasError(coordinator.Commit(std::move(direct), view.revision),
                   CoordinatorErrorCode::operation_failed);
      const auto submission = coordinator.CommitGeneratedTrajectory(
          MakeGeneratedForView(view), view.projectToken);
      const auto* submitted =
          std::get_if<GeneratedTrajectorySubmission>(&submission);
      pending = submitted && submitted->pending &&
                !submitted->view.snapshot->trajectories.at(kTestTrajectoryUuid)
                     .output;
      persistence::SaveSet variables;
      variables.variables = true;
      persistence::SaveResult failure;
      failure.variablesError = "intentional failure";
      auto inputFiles = persistence::SerializeDocument(*view.snapshot);
      view = std::get<DocumentView>(coordinator.RecordSavedFiles(
          inputFiles, variables, failure, view.projectToken));
      blockedAfterFailure =
          !view.snapshot->trajectories.at(kTestTrajectoryUuid).output;
      if (changeInputs) {
        auto modified = static_cast<DocumentContent>(*view.snapshot);
        auto trajectory = modified.trajectories.at(kTestTrajectoryUuid);
        trajectory.params.waypoints.front().pose.source =
            "Pose(4 m, 0 m, 0 rad)";
        modified.trajectories =
            modified.trajectories.set(kTestTrajectoryUuid, trajectory);
        view = std::get<DocumentView>(
            coordinator.Commit(std::move(modified), view.revision));
      }
      persistence::SaveSet inputs;
      inputs.project = true;
      inputs.variables = true;
      inputs.trajectories.insert(kTestTrajectoryUuid);
      inputFiles = persistence::SerializeDocument(*view.snapshot);
      view = std::get<DocumentView>(coordinator.RecordSavedFiles(
          std::move(inputFiles), inputs, {}, view.projectToken));
      accepted = view.snapshot->trajectories.at(kTestTrajectoryUuid)
                     .output.has_value();
      if (accepted) {
        Require(view.dirty.trajectories.at(kTestTrajectoryUuid),
                "accepted generated output was incorrectly marked saved");
      }
    });
    executor.RunAll();
    Require(rejectedDirect && pending && blockedAfterFailure,
            "generated output was accepted before its inputs were saved");
    Require(changeInputs ? (!accepted && failedStatus) : accepted,
            "pending generated output was not correctly revalidated");
  }
}

void TestGeneratedResultWaitsForFileWork() {
  ManualExecutor executor;
  auto initial = MakeTestDocument();
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  bool pending = false;
  bool accepted = false;
  executor.Post([&] {
    auto view = std::get<DocumentView>(coordinator.GetView());
    const auto baseline = persistence::SerializeDocument(*view.snapshot);
    view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, baseline, view.projectToken));
    BindTestProject(coordinator, view.projectToken);
    coordinator.AttachFilesystemQueue(filesystem.queue);
    filesystem.Hold();
    const auto submission = coordinator.CommitGeneratedTrajectory(
        MakeGeneratedForView(view), view.projectToken);
    const auto* submitted =
        std::get_if<GeneratedTrajectorySubmission>(&submission);
    pending =
        submitted && submitted->pending &&
        !submitted->view.snapshot->trajectories.at(kTestTrajectoryUuid).output;
  });
  executor.RunAll();
  filesystem.Release();
  executor.Post([&] {
    const auto view = std::get<DocumentView>(coordinator.GetView());
    accepted =
        view.snapshot->trajectories.at(kTestTrajectoryUuid).output.has_value();
  });
  executor.RunAll();
  Require(pending && accepted,
          "generated result did not wait for outstanding file work");
}

void TestOverlappingGeneratedResultsRemainPending() {
  ManualExecutor executor;
  auto initial = MakeTestDocument();
  QueueFixture filesystem{executor};
  DocumentCoordinator coordinator{initial, executor};
  bool acceptedFirst = false;
  bool acceptedSecond = false;
  executor.Post([&] {
    auto view = std::get<DocumentView>(coordinator.GetView());
    const auto baseline = persistence::SerializeDocument(*view.snapshot);
    view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, baseline, view.projectToken));
    BindTestProject(coordinator, view.projectToken);
    coordinator.AttachFilesystemQueue(filesystem.queue);
    filesystem.Hold();
    const auto pending = coordinator.CommitGeneratedTrajectory(
        MakeGeneratedForView(view), view.projectToken);
    Require(std::get<GeneratedTrajectorySubmission>(pending).pending,
            "first generated result was not queued");
    auto newer = MakeGeneratedForView(view);
    newer.output->waypoints.back() = wpi::units::second_t{0.5};
    const auto second = coordinator.CommitGeneratedTrajectory(
        std::move(newer), view.projectToken);
    Require(std::get<GeneratedTrajectorySubmission>(second).pending,
            "second generated result overtook a pending result");
  });
  executor.RunAll();
  filesystem.Release();
  executor.Post([&] {
    auto view = std::get<DocumentView>(coordinator.GetView());
    acceptedFirst = view.snapshot->trajectories.at(kTestTrajectoryUuid)
                        .output->waypoints.back() == wpi::units::second_t{1};
    persistence::SaveSet saveSet;
    saveSet.trajectories.insert(kTestTrajectoryUuid);
    view = std::get<DocumentView>(coordinator.RecordSavedFiles(
        persistence::SerializeDocument(*view.snapshot), saveSet, {},
        view.projectToken));
    acceptedSecond = view.snapshot->trajectories.at(kTestTrajectoryUuid)
                         .output->waypoints.back() == wpi::units::second_t{0.5};
  });
  executor.RunAll();
  Require(
      acceptedFirst && acceptedSecond,
      "overlapping generated results were not accepted in completion order");
}

void TestStalePendingResultDoesNotBlockLaterResult() {
  ManualExecutor executor;
  auto initial = MakeTestDocument();
  DocumentCoordinator coordinator{initial, executor};
  bool staleReported = false;
  bool laterAccepted = false;
  executor.Post([&] {
    auto view = std::get<DocumentView>(coordinator.GetView());
    const auto baseline = persistence::SerializeDocument(*view.snapshot);
    view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, baseline, view.projectToken));
    BindTestProject(coordinator, view.projectToken);
    coordinator.SubscribeStatus([&](const ServiceStatusEvent& event) {
      if (event.status &&
          event.status->operationId ==
              std::string{"pending:"} + kTestTrajectoryUuid &&
          event.status->state == ServiceStatusState::failed) {
        staleReported = true;
      }
    });
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.variablesSource += "\n";
    view = std::get<DocumentView>(
        coordinator.Commit(std::move(changed), view.revision));
    Require(std::get<GeneratedTrajectorySubmission>(
                coordinator.CommitGeneratedTrajectory(
                    MakeGeneratedForView(view), view.projectToken))
                .pending,
            "first generated result was not queued");
    changed = static_cast<DocumentContent>(*view.snapshot);
    auto trajectory = changed.trajectories.at(kTestTrajectoryUuid);
    trajectory.params.waypoints.front().pose.source = "Pose(4 m, 0 m, 0 rad)";
    changed.trajectories =
        changed.trajectories.set(kTestTrajectoryUuid, trajectory);
    view = std::get<DocumentView>(
        coordinator.Commit(std::move(changed), view.revision));
    auto later = MakeGeneratedForView(view);
    later.output->waypoints.back() = wpi::units::second_t{0.5};
    Require(std::get<GeneratedTrajectorySubmission>(
                coordinator.CommitGeneratedTrajectory(std::move(later),
                                                      view.projectToken))
                .pending,
            "second generated result was not queued");
    persistence::SaveSet saveSet;
    saveSet.variables = true;
    saveSet.trajectories.insert(kTestTrajectoryUuid);
    view = std::get<DocumentView>(coordinator.RecordSavedFiles(
        persistence::SerializeDocument(*view.snapshot), saveSet, {},
        view.projectToken));
    laterAccepted =
        view.snapshot->trajectories.at(kTestTrajectoryUuid).output &&
        view.snapshot->trajectories.at(kTestTrajectoryUuid)
                .output->waypoints.back() == wpi::units::second_t{0.5};
  });
  executor.RunAll();
  Require(staleReported && laterAccepted,
          "stale pending result blocked a later valid generation");
}

void TestRevertedInputsReleasePendingGeneration() {
  ManualExecutor executor;
  auto initial = MakeTestDocument();
  DocumentCoordinator coordinator{initial, executor};
  bool accepted = false;
  executor.Post([&] {
    auto view = std::get<DocumentView>(coordinator.GetView());
    const auto baseline = persistence::SerializeDocument(*view.snapshot);
    view = std::get<DocumentView>(
        coordinator.ReplaceProject(initial, baseline, view.projectToken));
    BindTestProject(coordinator, view.projectToken);
    auto changed = static_cast<DocumentContent>(*view.snapshot);
    changed.variablesSource += "\n";
    view = std::get<DocumentView>(
        coordinator.Commit(std::move(changed), view.revision));
    const auto pending = coordinator.CommitGeneratedTrajectory(
        MakeGeneratedForView(view), view.projectToken);
    Require(std::get<GeneratedTrajectorySubmission>(pending).pending,
            "generated result did not wait for edited inputs");
    view = std::get<DocumentView>(coordinator.Undo());
    accepted =
        !view.dirty.variables &&
        view.snapshot->trajectories.at(kTestTrajectoryUuid).output.has_value();
  });
  executor.RunAll();
  Require(accepted, "reverted saved inputs did not release pending generation");
}

void TestCompletedStatusRetentionIsBounded() {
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
  Require(statuses.size() == 101 && hasOperation("active") &&
              !hasOperation("completed-4") && hasOperation("completed-5") &&
              hasOperation("completed-104"),
          "completed status retention was not bounded to the newest entries");
}

}  // namespace

int main() {
  try {
    TestFilesystemQueuePhases();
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
    TestPersistenceService();
    TestInMemoryProjectAndFirstSave();
    TestGeneratedResultWaitsForSavedInputs();
    TestGeneratedResultWaitsForFileWork();
    TestOverlappingGeneratedResultsRemainPending();
    TestStalePendingResultDoesNotBlockLaterResult();
    TestRevertedInputsReleasePendingGeneration();
    TestWorkspaceServiceLifecycle();
    TestWorkspaceCreatedAfterClose();
    TestTrajectoryCompletionAfterCommitFailure();
    TestWorkspaceDestructionDrainsQueuedWork();
    TestCompletedStatusRetentionIsBounded();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
