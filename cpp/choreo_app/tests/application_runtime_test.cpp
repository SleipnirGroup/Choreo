// Copyright (c) Choreo contributors

#include <atomic>
#include <chrono>
#include <future>
#include <stdexcept>
#include <utility>
#include <variant>

#include "choreo/application/runtime.hpp"
#include "document_test_fixture.hpp"

namespace {

void Require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

}  // namespace

int main() {
  using namespace choreo::application;
  using namespace choreo::document;
  using namespace choreo::document::application;
  using namespace std::chrono_literals;

  std::atomic_int taskErrors{0};
  ApplicationRuntime runtime{static_cast<DocumentContent>(MakeTestDocument()),
                             {},
                             [&](std::exception_ptr) { ++taskErrors; }};
  std::promise<bool> taskResult;
  std::promise<void> nestedTaskResult;
  auto taskFuture = taskResult.get_future();
  auto nestedTaskFuture = nestedTaskResult.get_future();

  runtime.Executor().Post([&] {
    const bool onOwnerContext = runtime.Executor().IsCurrent();
    runtime.Executor().Post([&] { nestedTaskResult.set_value(); });
    const bool nestedTaskWasDeferred =
        nestedTaskFuture.wait_for(0ms) == std::future_status::timeout;
    const auto view = runtime.Documents().GetView();
    taskResult.set_value(onOwnerContext && nestedTaskWasDeferred &&
                         std::holds_alternative<DocumentView>(view));
  });

  runtime.Start();
  const bool taskCompleted =
      taskFuture.wait_for(3s) == std::future_status::ready;
  const bool taskUsedOwnerContext = taskCompleted && taskFuture.get();
  const bool nestedTaskCompleted =
      nestedTaskFuture.wait_for(3s) == std::future_status::ready;
  runtime.Stop();

  {
    ApplicationRuntime automaticStop{
        static_cast<DocumentContent>(MakeTestDocument())};
    automaticStop.Start();
  }

  Require(taskUsedOwnerContext,
          "posted work did not run deferred on the runtime owner context");
  Require(nestedTaskCompleted,
          "a task posted from the event loop was not subsequently executed");
  Require(taskErrors == 0, "runtime reported an unexpected task error");
  Require(!runtime.IsRunning(), "runtime remained running after Stop");
  return 0;
}
