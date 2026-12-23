// Copyright (c) Choreo contributors

#include "choreo/document/document_coordinator.hpp"

#include <algorithm>
#include <deque>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "document_test_fixture.hpp"

namespace {

using namespace choreo::document;
using namespace choreo::document::application;

void Require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

class ManualExecutor final : public SerializedExecutor {
 public:
  void Post(Task task) override {
    std::lock_guard lock{mutex_};
    tasks_.push_back(std::move(task));
  }

  bool IsCurrent() const noexcept override { return current_ == this; }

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
  static thread_local const ManualExecutor* current_;
};

thread_local const ManualExecutor* ManualExecutor::current_ = nullptr;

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

void TestOwnerContextRequired() {
  ManualExecutor executor;
  DocumentCoordinator coordinator{MakeTestDocument(), executor};
  bool rejected = false;
  try {
    static_cast<void>(coordinator.GetView());
  } catch (const std::logic_error&) {
    rejected = true;
  }
  Require(rejected,
          "coordinator allowed access outside its serialized context");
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

  std::optional<OperationResult<DocumentView>> currentGeneration;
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
    TestConcurrentRevisionGuard();
    TestConsistentViewsAndOrderedNotifications();
    TestShutdownRejectsQueuedNotifications();
    TestUndoRedoViews();
    TestOwnerContextRequired();
    TestProjectTokenRejectsStaleResults();
    TestStatusSequenceAndSubscriptionSnapshot();
    TestProjectLifecycleAdvancesToken();
    TestCompletedStatusRetentionIsBounded();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
