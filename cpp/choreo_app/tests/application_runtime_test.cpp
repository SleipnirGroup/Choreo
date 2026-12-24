// Copyright (c) Choreo contributors

#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <stdexcept>
#include <string>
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

void TestRuntimeFlushesWorkspace() {
  using namespace choreo::application;
  using namespace choreo::document;
  using namespace choreo::document::application;
  using namespace std::chrono_literals;

  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-runtime-save-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "runtime test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  session::DocumentStore source{initial};
  workspace::CreateProjectFiles(
      files, persistence::SerializeDocument(*source.Snapshot()));

  ApplicationRuntime runtime{static_cast<DocumentContent>(initial)};
  runtime.Start();
  std::promise<bool> opened;
  auto openedFuture = opened.get_future();
  runtime.Executor().Post([&] {
    runtime.Workspace().CloseProject(
        [&](auto closed) {
          if (!std::holds_alternative<std::monostate>(closed)) {
            opened.set_value(false);
            return;
          }
          auto incomplete = files;
          incomplete.trajectories.clear();
          runtime.Workspace().OpenProject(incomplete, [&](auto result) {
            if (!std::holds_alternative<workspace::WorkspaceError>(result)) {
              opened.set_value(false);
              return;
            }
            runtime.Workspace().OpenProject(
                files.project, [&](auto discovered) {
                  const auto* view = std::get_if<DocumentView>(&discovered);
                  opened.set_value(view && view->snapshot->trajectories.find(
                                               kTestTrajectoryUuid));
                });
          });
        },
        true);
  });
  Require(openedFuture.wait_for(5s) == std::future_status::ready &&
              openedFuture.get(),
          "runtime workspace could not open the project");

  std::filesystem::rename(files.variables, root / "variables.backup");
  Require(std::filesystem::create_directory(files.variables),
          "could not create the intentional runtime save failure");
  std::promise<bool> edited;
  auto editedFuture = edited.get_future();
  runtime.Executor().Post([&] {
    const auto view = std::get<DocumentView>(runtime.Documents().GetView());
    auto content = static_cast<DocumentContent>(*view.snapshot);
    content.project.name = "Saved on shutdown";
    content.variablesSource += "\n";
    edited.set_value(std::holds_alternative<DocumentView>(
        runtime.Documents().Commit(std::move(content), view.revision)));
  });
  Require(editedFuture.wait_for(5s) == std::future_status::ready &&
              editedFuture.get(),
          "runtime could not edit the project");
  bool failed = false;
  try {
    runtime.Stop();
  } catch (const std::runtime_error&) {
    failed = true;
  }
  Require(failed, "runtime shutdown hid a failed autosave");
  std::filesystem::remove(files.variables);
  std::filesystem::rename(root / "variables.backup", files.variables);
  runtime.Stop();
  const auto saved =
      persistence::DeserializeDocument(persistence::ReadDocumentFiles(files));
  Require(saved.project.name == "Saved on shutdown" &&
              saved.variablesSource == initial.variablesSource + "\n",
          "runtime did not flush pending edits before shutdown");
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(root);
}

void TestRuntimeProtectsInMemoryProject() {
  using namespace choreo::application;
  using namespace choreo::document;
  using namespace choreo::document::application;
  using namespace std::chrono_literals;

  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-runtime-memory-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "runtime in-memory test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  ApplicationRuntime runtime{static_cast<DocumentContent>(MakeTestDocument())};
  runtime.Start();
  bool rejected = false;
  try {
    runtime.Stop();
  } catch (const std::runtime_error&) {
    rejected = true;
  }
  Require(rejected && runtime.IsRunning(),
          "runtime discarded an unsaved in-memory project");
  std::promise<void> responsive;
  auto future = responsive.get_future();
  runtime.Executor().Post([&] { responsive.set_value(); });
  Require(future.wait_for(3s) == std::future_status::ready,
          "rejected shutdown stopped the runtime");
  std::promise<bool> saved;
  auto savedFuture = saved.get_future();
  runtime.Executor().Post([&] {
    runtime.Workspace().SaveInMemoryProject(files, [&](auto result) {
      if (!std::holds_alternative<DocumentView>(result)) {
        saved.set_value(false);
        return;
      }
      const auto view = std::get<DocumentView>(runtime.Documents().GetView());
      auto changed = static_cast<DocumentContent>(*view.snapshot);
      changed.project.name = "Edited after first save";
      saved.set_value(std::holds_alternative<DocumentView>(
          runtime.Documents().Commit(std::move(changed), view.revision)));
    });
  });
  Require(savedFuture.wait_for(5s) == std::future_status::ready &&
              savedFuture.get(),
          "could not save the project after rejected shutdown");
  runtime.Stop();
  const auto disk =
      persistence::DeserializeDocument(persistence::ReadDocumentFiles(files));
  Require(disk.project.name == "Edited after first save",
          "runtime did not flush the edit after first save");
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(root);
}

void TestRuntimeReportsUnexpectedDestruction() {
  using namespace choreo::application;
  using namespace choreo::document;

  bool reported = false;
  {
    ApplicationRuntime runtime{
        static_cast<DocumentContent>(MakeTestDocument()),
        {},
        [&](std::exception_ptr error) {
          try {
            std::rethrow_exception(error);
          } catch (const std::runtime_error& exception) {
            reported = std::string{exception.what()}.find(
                           "explicitly discarded") != std::string::npos;
          }
        }};
  }
  Require(reported, "unexpected destruction did not report unsaved work");
}

void TestRuntimeDestructionAfterFailedFlush() {
  using namespace choreo::application;
  using namespace choreo::document;
  using namespace choreo::document::application;
  using namespace std::chrono_literals;

  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-runtime-failed-flush-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "runtime failed-flush test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  session::DocumentStore source{initial};
  workspace::CreateProjectFiles(
      files, persistence::SerializeDocument(*source.Snapshot()));
  std::atomic_bool reported{false};
  {
    ApplicationRuntime runtime{
        static_cast<DocumentContent>(initial), {}, [&](std::exception_ptr) {
          reported.store(true);
        }};
    runtime.Start();
    std::promise<bool> opened;
    auto openedFuture = opened.get_future();
    runtime.Executor().Post([&] {
      runtime.Workspace().CloseProject(
          [&](auto closed) {
            if (!std::holds_alternative<std::monostate>(closed)) {
              opened.set_value(false);
              return;
            }
            runtime.Workspace().OpenProject(files, [&](auto result) {
              opened.set_value(std::holds_alternative<DocumentView>(result));
            });
          },
          true);
    });
    Require(openedFuture.wait_for(5s) == std::future_status::ready &&
                openedFuture.get(),
            "could not open failed-flush project");
    std::filesystem::rename(files.variables, root / "variables.backup");
    Require(std::filesystem::create_directory(files.variables),
            "could not create failed-flush fixture");
    std::promise<bool> edited;
    auto editedFuture = edited.get_future();
    runtime.Executor().Post([&] {
      auto view = std::get<DocumentView>(runtime.Documents().GetView());
      auto document = static_cast<DocumentContent>(*view.snapshot);
      document.variablesSource += "\n";
      edited.set_value(std::holds_alternative<DocumentView>(
          runtime.Documents().Commit(std::move(document), view.revision)));
    });
    Require(editedFuture.wait_for(5s) == std::future_status::ready &&
                editedFuture.get(),
            "could not prepare failed-flush edit");
  }
  Require(reported.load(), "failed flush was not reported during destruction");
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root / "variables.backup");
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.trajectories.at(kTestTrajectoryUuid));
  std::filesystem::remove(root);
}

void TestRuntimeStopsDuringTrajectoryChange() {
  using namespace choreo::application;
  using namespace choreo::document;
  using namespace choreo::document::application;
  using namespace std::chrono_literals;

  const auto root =
      std::filesystem::temp_directory_path() /
      ("choreo-runtime-trajectory-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(root),
          "runtime trajectory test directory already exists");
  persistence::DocumentFiles files{root / "project.chor",
                                   {{kTestTrajectoryUuid, root / "route.traj"}},
                                   root / "variables.chex"};
  auto initial = MakeTestDocument();
  session::DocumentStore source{initial};
  workspace::CreateProjectFiles(
      files, persistence::SerializeDocument(*source.Snapshot()));
  ApplicationRuntime runtime{static_cast<DocumentContent>(initial)};
  runtime.Start();
  std::promise<bool> opened;
  auto openedFuture = opened.get_future();
  runtime.Executor().Post([&] {
    runtime.Workspace().CloseProject(
        [&](auto closed) {
          if (!std::holds_alternative<std::monostate>(closed)) {
            opened.set_value(false);
            return;
          }
          runtime.Workspace().OpenProject(files, [&](auto result) {
            opened.set_value(std::holds_alternative<DocumentView>(result));
          });
        },
        true);
  });
  Require(openedFuture.wait_for(5s) == std::future_status::ready &&
              openedFuture.get(),
          "could not open runtime trajectory project");
  std::promise<void> requested;
  auto requestedFuture = requested.get_future();
  std::promise<bool> completed;
  auto completedFuture = completed.get_future();
  runtime.Executor().Post([&] {
    runtime.Workspace().DeleteTrajectory(
        files, kTestTrajectoryUuid, [&](auto result) {
          completed.set_value(std::holds_alternative<std::monostate>(result));
        });
    requested.set_value();
  });
  Require(requestedFuture.wait_for(5s) == std::future_status::ready,
          "trajectory deletion was not requested");
  runtime.Stop();
  Require(
      completedFuture.wait_for(5s) == std::future_status::ready &&
          completedFuture.get() &&
          !std::filesystem::exists(files.trajectories.at(kTestTrajectoryUuid)),
      "runtime stopped before trajectory deletion completed");
  std::filesystem::remove(files.project);
  std::filesystem::remove(files.variables);
  std::filesystem::remove(root);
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
    const bool onEventLoopThread = runtime.Executor().IsCurrent();
    runtime.Executor().Post([&] { nestedTaskResult.set_value(); });
    const bool nestedTaskWasDeferred =
        nestedTaskFuture.wait_for(0ms) == std::future_status::timeout;
    const auto view = runtime.Documents().GetView();
    taskResult.set_value(onEventLoopThread && nestedTaskWasDeferred &&
                         std::holds_alternative<DocumentView>(view));
  });

  runtime.Start();
  const bool taskCompleted =
      taskFuture.wait_for(3s) == std::future_status::ready;
  const bool taskUsedEventLoopThread = taskCompleted && taskFuture.get();
  const bool nestedTaskCompleted =
      nestedTaskFuture.wait_for(3s) == std::future_status::ready;
  runtime.Stop(true);

  {
    ApplicationRuntime automaticStop{
        static_cast<DocumentContent>(MakeTestDocument())};
    automaticStop.Start();
    std::promise<bool> closed;
    auto closedFuture = closed.get_future();
    automaticStop.Executor().Post([&] {
      automaticStop.Workspace().CloseProject(
          [&](auto result) {
            closed.set_value(std::holds_alternative<std::monostate>(result));
          },
          true);
    });
    Require(closedFuture.wait_for(3s) == std::future_status::ready &&
                closedFuture.get(),
            "could not close the project before automatic shutdown");
  }

  Require(taskUsedEventLoopThread,
          "posted work did not run deferred on the event-loop thread");
  Require(nestedTaskCompleted,
          "a task posted from the event loop was not subsequently executed");
  Require(taskErrors == 0, "runtime reported an unexpected task error");
  Require(!runtime.IsRunning(), "runtime remained running after Stop");
  TestRuntimeFlushesWorkspace();
  TestRuntimeProtectsInMemoryProject();
  TestRuntimeReportsUnexpectedDestruction();
  TestRuntimeDestructionAfterFailedFlush();
  TestRuntimeStopsDuringTrajectoryChange();
  return 0;
}
