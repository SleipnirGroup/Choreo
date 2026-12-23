// Copyright (c) Choreo contributors

#include "choreo/document/document_coordinator.hpp"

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

bool HasError(const OperationResult<DocumentView>& result,
              CoordinatorErrorCode code) {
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
  std::optional<DocumentSubscription> subscription;
  executor.Post([&] {
    subscription = coordinator.Subscribe(
        [&](const DocumentEvent& event) { events.push_back(event); });
  });
  executor.RunAll();
  Require(subscription.has_value(), "subscription setup failed");

  auto changed = static_cast<DocumentContent>(MakeTestDocument());
  changed.project.name = "Changed";
  std::optional<OperationResult<DocumentView>> commitResult;
  std::optional<OperationResult<std::monostate>> shutdownResult;
  executor.Post([&] {
    commitResult = coordinator.Commit(std::move(changed), 0);
    shutdownResult = coordinator.Shutdown();
  });
  executor.RunAll();
  Require(commitResult && std::holds_alternative<DocumentView>(*commitResult) &&
              shutdownResult &&
              std::holds_alternative<std::monostate>(*shutdownResult) &&
              events.empty(),
          "shutdown did not suppress a queued late notification");

  std::optional<OperationResult<DocumentView>> stoppedResult;
  executor.Post([&] { stoppedResult = coordinator.GetView(); });
  executor.RunAll();
  Require(stoppedResult && HasError(*stoppedResult,
                                    CoordinatorErrorCode::coordinator_stopped),
          "coordinator accepted work after shutdown");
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

}  // namespace

int main() {
  try {
    TestConcurrentRevisionGuard();
    TestConsistentViewsAndOrderedNotifications();
    TestShutdownRejectsQueuedNotifications();
    TestUndoRedoViews();
    TestOwnerContextRequired();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
