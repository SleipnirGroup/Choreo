// Copyright (c) Choreo contributors

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>

#include "../../../api/cpp/tests/socket_test_helpers.hpp"
#include "choreo/application/runtime.hpp"
#include "choreo/async/callback.hpp"
#include "choreo/async/task_scope.hpp"
#include "document_test_fixture.hpp"

namespace {

void Require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

template <typename Result, typename Callback>
coro::task<void> CaptureWorkspaceResult(coro::task<Result> task,
                                        Callback callback) {
  callback(co_await std::move(task));
}

template <typename Result, typename Callback>
void StartWorkspaceTask(choreo::async::AsyncTaskScope& scope,
                        coro::task<Result> task, Callback callback) {
  scope.Start(CaptureWorkspaceResult(std::move(task), std::move(callback)));
}

struct RuntimeScopeEvent {
  std::coroutine_handle<> continuation;

  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> handle) noexcept {
    continuation = handle;
  }
  void await_resume() const noexcept {}
};

coro::task<void> RuntimeScopedTask(
    RuntimeScopeEvent& event,
    choreo::document::application::SequentialExecutor& executor,
    bool& resumedOnExecutor) {
  co_await event;
  co_await choreo::async::ExecutorDispatch{executor};
  resumedOnExecutor = executor.IsCurrent();
}

coro::task<void> RuntimeScopeJoin(choreo::async::AsyncTaskScope& scope,
                                  std::promise<void>& done) {
  co_await scope.Join();
  done.set_value();
}

coro::task<void> RuntimeCallbackTask(
    choreo::document::application::SequentialExecutor& executor,
    choreo::async::CallbackAwaiter<int>::Completion& completion,
    bool& completed) {
  auto result = co_await choreo::async::CallbackAwaiter<int>{
      executor, {}, [&](auto callback) { completion = std::move(callback); }};
  completed = executor.IsCurrent() && std::get<int>(result) == 42;
}

void TestRuntimeTaskScope() {
  using namespace choreo::application;
  using namespace choreo::document;
  using namespace std::chrono_literals;

  ApplicationRuntime runtime{static_cast<DocumentContent>(MakeTestDocument())};
  std::atomic_int errors{0};
  choreo::async::AsyncTaskScope scope{runtime.Executor(),
                                      [&](std::exception_ptr) { ++errors; }};
  RuntimeScopeEvent event;
  bool resumedOnExecutor = false;
  bool callbackCompleted = false;
  choreo::async::CallbackAwaiter<int>::Completion completion;
  std::optional<coro::task<void>> join;
  std::promise<void> started;
  auto startedFuture = started.get_future();
  std::promise<void> done;
  auto doneFuture = done.get_future();
  runtime.Start();
  runtime.Executor().Post([&] {
    scope.Start(
        RuntimeScopedTask(event, runtime.Executor(), resumedOnExecutor));
    scope.Start(
        RuntimeCallbackTask(runtime.Executor(), completion, callbackCompleted));
    scope.Close();
    join.emplace(RuntimeScopeJoin(scope, done));
    join->resume();
    started.set_value();
  });
  Require(startedFuture.wait_for(3s) == std::future_status::ready,
          "runtime task scope did not start");
  std::thread worker{[&] {
    runtime.Executor().Post(
        [&] { std::exchange(event.continuation, {}).resume(); });
    completion(42);
    completion(43);
  }};
  worker.join();
  Require(doneFuture.wait_for(3s) == std::future_status::ready,
          "runtime task scope did not drain");
  std::promise<void> barrier;
  auto barrierFuture = barrier.get_future();
  runtime.Executor().Post([&] { barrier.set_value(); });
  Require(barrierFuture.wait_for(3s) == std::future_status::ready &&
              resumedOnExecutor && callbackCompleted && errors == 0,
          "runtime task scope lost executor affinity or reported an error");
  runtime.Stop(true);
}

coro::task<void> RuntimeAcceptedOperation(
    choreo::application::ApplicationRuntime& runtime,
    choreo::async::CallbackAwaiter<int>::Completion& completion,
    std::promise<bool>& committed) {
  auto result = co_await choreo::async::CallbackAwaiter<int>{
      runtime.Executor(), {}, [&](auto callback) {
        completion = std::move(callback);
      }};
  const auto view = std::get<choreo::document::application::DocumentView>(
      runtime.Documents().GetView());
  auto content = static_cast<choreo::document::DocumentContent>(*view.snapshot);
  content.project.name = "accepted operation completed";
  committed.set_value(
      std::get<int>(result) == 42 &&
      std::holds_alternative<choreo::document::application::DocumentView>(
          runtime.Documents().Commit(std::move(content), view.revision)));
}

void TestRuntimeDrainsServiceOperations() {
  using namespace choreo::document;
  using namespace choreo::document::application;
  using namespace std::chrono_literals;
  choreo::application::ApplicationRuntime runtime{
      static_cast<DocumentContent>(MakeTestDocument())};
  choreo::async::CallbackAwaiter<int>::Completion completion;
  std::promise<void> accepted;
  auto acceptedFuture = accepted.get_future();
  std::promise<bool> committed;
  auto committedFuture = committed.get_future();
  runtime.Start();
  runtime.Executor().Post([&] {
    const auto token =
        std::get<ProjectToken>(runtime.Documents().GetProjectToken());
    const auto result = runtime.Operations().Start(
        ServiceKind::generation, token, [&](std::string) {
          return RuntimeAcceptedOperation(runtime, completion, committed);
        });
    if (!std::holds_alternative<AcceptedServiceOperation>(result)) {
      accepted.set_exception(std::make_exception_ptr(
          std::runtime_error("operation was rejected")));
      return;
    }
    accepted.set_value();
  });
  Require(acceptedFuture.wait_for(5s) == std::future_status::ready,
          "service operation was not admitted");
  acceptedFuture.get();
  auto stopping = std::async(std::launch::async, [&] { runtime.Stop(true); });
  for (int i = 0; i < 500 && runtime.IsRunning(); ++i) {
    std::this_thread::sleep_for(1ms);
  }
  Require(!runtime.IsRunning() &&
              stopping.wait_for(0ms) != std::future_status::ready,
          "runtime did not wait for accepted service work");
  completion(42);
  Require(committedFuture.wait_for(5s) == std::future_status::ready &&
              committedFuture.get(),
          "accepted service work could not finish before document quiescence");
  Require(stopping.wait_for(5s) == std::future_status::ready,
          "runtime did not finish after service work drained");
  stopping.get();
}

coro::task<void> HttpImmediateOperation() {
  co_return;
}

coro::task<void> HttpDelayedOperation(
    choreo::document::application::SequentialExecutor& executor,
    choreo::async::CallbackAwaiter<int>::Completion& completion) {
  const auto result = co_await choreo::async::CallbackAwaiter<int>{
      executor, {}, [&](auto callback) { completion = std::move(callback); }};
  if (std::get<int>(result) != 42) {
    throw std::runtime_error("unexpected operation completion");
  }
}

coro::task<void> HttpProgressOperation(
    choreo::document::application::DocumentCoordinator& coordinator,
    choreo::document::application::SequentialExecutor& executor,
    choreo::document::application::ProjectToken token, std::string id,
    choreo::async::CallbackAwaiter<int>::Completion& completion) {
  using namespace choreo::document::application;
  const auto status =
      coordinator.PublishStatus({ServiceKind::generation, std::move(id),
                                 ServiceStatusState::running, 0.5, "halfway"},
                                token);
  if (const auto* error = std::get_if<CoordinatorError>(&status)) {
    throw std::runtime_error(error->message);
  }
  co_await HttpDelayedOperation(executor, completion);
}

void TestServiceHttpAcknowledgementAndResync() {
  using namespace choreo::document;
  using namespace choreo::document::application;
  using namespace choreo::test;
  using namespace std::chrono_literals;
#ifdef _WIN32
  WSADATA winsockData;
  Require(WSAStartup(MAKEWORD(2, 2), &winsockData) == 0,
          "could not initialize loopback sockets");
#endif
  std::atomic_int errors{0};
  choreo::application::ApplicationRuntime runtime{
      static_cast<DocumentContent>(MakeTestDocument()),
      {},
      [&](std::exception_ptr) { ++errors; }};
  choreo::async::CallbackAwaiter<int>::Completion completion;
  choreo::async::CallbackAwaiter<int>::Completion pendingCompletion;
  std::promise<std::string> admitted;
  auto admittedFuture = admitted.get_future();
  std::promise<std::string> pendingAdmitted;
  auto pendingAdmittedFuture = pendingAdmitted.get_future();
  std::promise<void> succeeded;
  auto succeededFuture = succeeded.get_future();
  std::promise<std::uint64_t> subscribed;
  auto subscribedFuture = subscribed.get_future();
  std::promise<void> webSocketOpened;
  auto webSocketOpenedFuture = webSocketOpened.get_future();
  std::promise<void> webSocketClosed;
  auto webSocketClosedFuture = webSocketClosed.get_future();
  auto webSocketSubscription = std::make_shared<std::optional<std::uint64_t>>();
  std::string delayedId;
  std::atomic_bool terminalBeforeAck{false};
  runtime.Executor().Post([&] {
    const auto subscription = runtime.Documents().SubscribeStatus(
        [&](const ServiceStatusEvent& event) {
          if (event.status && event.status->operationId == delayedId &&
              event.status->state == ServiceStatusState::succeeded) {
            succeeded.set_value();
          }
        });
    subscribed.set_value(subscription.id);
  });
  Require(subscribedFuture.wait_for(5s) == std::future_status::ready,
          "could not subscribe to service status");
  const auto subscriptionId = subscribedFuture.get();
  choreo::api::WebSocketCallbacks statusCallbacks;
  statusCallbacks.onOpen = [&, webSocketSubscription](
                               choreo::api::WebSocketId id, std::string_view) {
    const auto subscription = runtime.Documents().SubscribeStatus(
        [&, id](const ServiceStatusEvent& event) {
          if (event.status) {
            runtime.Server().SendText(
                id, event.status->operationId + ":" +
                        std::to_string(static_cast<int>(event.status->state)));
          }
        });
    *webSocketSubscription = subscription.id;
    webSocketOpened.set_value();
  };
  statusCallbacks.onClose = [&, webSocketSubscription](choreo::api::WebSocketId,
                                                       std::uint16_t,
                                                       std::string_view) {
    if (*webSocketSubscription) {
      const auto result =
          runtime.Documents().UnsubscribeStatus(**webSocketSubscription);
      if (!std::holds_alternative<std::monostate>(result)) {
        webSocketClosed.set_exception(std::make_exception_ptr(
            std::runtime_error("could not unsubscribe WebSocket")));
        return;
      }
      webSocketSubscription->reset();
    }
    webSocketClosed.set_value();
  };
  runtime.Server().RegisterWebSocketRoute("/events",
                                          std::move(statusCallbacks));
  runtime.Server().RegisterRoute(
      "POST", "/immediate", [&](const choreo::api::HttpRequest&) {
        const auto token =
            std::get<ProjectToken>(runtime.Documents().GetProjectToken());
        const auto result = runtime.Operations().Start(
            ServiceKind::generation, token,
            [](std::string) { return HttpImmediateOperation(); });
        if (const auto* error =
                std::get_if<ServiceOperationAdmissionError>(&result)) {
          return choreo::api::HttpResponse{503, "text/plain", error->message};
        }
        const auto id = std::get<AcceptedServiceOperation>(result).id;
        const auto snapshot = runtime.Documents().GetStatusSnapshot();
        terminalBeforeAck =
            std::any_of(snapshot.statuses.begin(), snapshot.statuses.end(),
                        [&](const ServiceStatus& status) {
                          return status.operationId == id &&
                                 status.state == ServiceStatusState::succeeded;
                        });
        return choreo::api::HttpResponse{202, "text/plain", id};
      });
  runtime.Server().RegisterRoute(
      "POST", "/pending", [&](const choreo::api::HttpRequest&) {
        const auto token =
            std::get<ProjectToken>(runtime.Documents().GetProjectToken());
        const auto result = runtime.Operations().Start(
            ServiceKind::generation, token, [&, token](std::string id) {
              return HttpProgressOperation(runtime.Documents(),
                                           runtime.Executor(), token,
                                           std::move(id), pendingCompletion);
            });
        if (const auto* error =
                std::get_if<ServiceOperationAdmissionError>(&result)) {
          pendingAdmitted.set_exception(
              std::make_exception_ptr(std::runtime_error(error->message)));
          return choreo::api::HttpResponse{503, "text/plain", error->message};
        }
        const auto id = std::get<AcceptedServiceOperation>(result).id;
        pendingAdmitted.set_value(id);
        return choreo::api::HttpResponse{202, "text/plain", id};
      });
  runtime.Server().RegisterRoute(
      "POST", "/delayed", [&](const choreo::api::HttpRequest&) {
        const auto token =
            std::get<ProjectToken>(runtime.Documents().GetProjectToken());
        const auto result = runtime.Operations().Start(
            ServiceKind::generation, token, [&](std::string) {
              return HttpDelayedOperation(runtime.Executor(), completion);
            });
        if (const auto* error =
                std::get_if<ServiceOperationAdmissionError>(&result)) {
          admitted.set_exception(
              std::make_exception_ptr(std::runtime_error(error->message)));
          return choreo::api::HttpResponse{503, "text/plain", error->message};
        }
        delayedId = std::get<AcceptedServiceOperation>(result).id;
        admitted.set_value(delayedId);
        return choreo::api::HttpResponse{202, "text/plain", delayedId};
      });
  runtime.Server().RegisterRoute(
      "GET", "/snapshot", [&](const choreo::api::HttpRequest&) {
        const auto snapshot = runtime.Documents().GetStatusSnapshot();
        std::string body = std::to_string(snapshot.sequence);
        for (const auto& status : snapshot.statuses) {
          body += "|" + status.operationId + ":" +
                  std::to_string(static_cast<int>(status.state));
          if (status.progress) {
            body += ":" + std::to_string(*status.progress);
          }
        }
        return choreo::api::HttpResponse{200, "text/plain", std::move(body)};
      });
  runtime.Start();
  const auto host = "127.0.0.1:" + std::to_string(runtime.Server().Port());
  const auto statusSocket = ConnectToPort(runtime.Server().Port());
  Require(
      statusSocket != kInvalidSocket &&
          SendAll(statusSocket,
                  "GET /events HTTP/1.1\r\nHost: " + host +
                      "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                      "Sec-WebSocket-Version: 13\r\n"
                      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n"),
      "could not open status WebSocket");
  const auto handshake = ReadUntil(statusSocket, "\r\n\r\n");
  Require(handshake.find("101 Switching Protocols") != std::string::npos &&
              webSocketOpenedFuture.wait_for(5s) == std::future_status::ready,
          "status WebSocket did not subscribe");
  webSocketOpenedFuture.get();
  const auto immediate =
      Exchange(runtime.Server().Port(),
               "POST /immediate HTTP/1.1\r\nHost: " + host +
                   "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
  Require(
      immediate.find("202 Accepted") != std::string::npos && terminalBeforeAck,
      "immediate operation did not acknowledge a completed status");
  const auto bodyOffset = immediate.find("\r\n\r\n");
  Require(bodyOffset != std::string::npos, "acknowledgement lacked a body");
  const auto statusMessage =
      immediate.substr(bodyOffset + 4) + ":" +
      std::to_string(static_cast<int>(ServiceStatusState::succeeded));
  Require(ReadUntil(statusSocket, statusMessage).find(statusMessage) !=
              std::string::npos,
          "WebSocket subscriber did not receive the terminal status");
  const auto pending =
      Exchange(runtime.Server().Port(),
               "POST /pending HTTP/1.1\r\nHost: " + host +
                   "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
  Require(pendingAdmittedFuture.wait_for(5s) == std::future_status::ready,
          "pending operation was not admitted");
  const auto pendingId = pendingAdmittedFuture.get();
  Require(pending.find("202 Accepted") != std::string::npos &&
              pending.find(pendingId) != std::string::npos,
          "pending work did not receive a prompt operation ID");
  const auto pendingSnapshot = Exchange(
      runtime.Server().Port(), "GET /snapshot HTTP/1.1\r\nHost: " + host +
                                   "\r\nConnection: close\r\n\r\n");
  Require(pendingSnapshot.find(
              pendingId + ":" +
              std::to_string(static_cast<int>(ServiceStatusState::running)) +
              ":0.500000") != std::string::npos,
          "acknowledged operation was not running in the status snapshot");
  pendingCompletion(42);
  const auto socket = ConnectToPort(runtime.Server().Port());
  Require(socket != kInvalidSocket &&
              SendAll(socket,
                      "POST /delayed HTTP/1.1\r\nHost: " + host +
                          "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"),
          "could not submit disconnect test request");
  CloseSocket(socket);
  Require(admittedFuture.wait_for(5s) == std::future_status::ready,
          "disconnected request did not admit its operation");
  const auto id = admittedFuture.get();
  completion(42);
  Require(succeededFuture.wait_for(5s) == std::future_status::ready,
          "accepted work or its status was lost after disconnect");
  const auto snapshot = Exchange(runtime.Server().Port(),
                                 "GET /snapshot HTTP/1.1\r\nHost: " + host +
                                     "\r\nConnection: close\r\n\r\n");
  Require(snapshot.find("200 OK") != std::string::npos &&
              snapshot.find(id + ":" +
                            std::to_string(static_cast<int>(
                                ServiceStatusState::succeeded))) !=
                  std::string::npos,
          "status snapshot did not resynchronize the disconnected client");
  std::promise<void> unsubscribed;
  auto unsubscribedFuture = unsubscribed.get_future();
  runtime.Executor().Post([&] {
    const auto result = runtime.Documents().UnsubscribeStatus(subscriptionId);
    if (std::holds_alternative<std::monostate>(result)) {
      unsubscribed.set_value();
    } else {
      unsubscribed.set_exception(std::make_exception_ptr(
          std::runtime_error("could not unsubscribe status listener")));
    }
  });
  Require(unsubscribedFuture.wait_for(5s) == std::future_status::ready,
          "status listener did not unsubscribe");
  unsubscribedFuture.get();
  Require(SendAll(statusSocket, std::string{"\x88\x80\0\0\0\0", 6}) &&
              webSocketClosedFuture.wait_for(5s) == std::future_status::ready,
          "status WebSocket did not close");
  webSocketClosedFuture.get();
  CloseSocket(statusSocket);
  runtime.Stop(true);
  Require(errors == 0, "HTTP service operation reported an unexpected error");
#ifdef _WIN32
  WSACleanup();
#endif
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
  choreo::async::AsyncTaskScope workspaceTasks{
      runtime.Executor(),
      [&](std::exception_ptr error) { opened.set_exception(error); }};
  runtime.Executor().Post([&] {
    StartWorkspaceTask(
        workspaceTasks, runtime.Workspace().CloseProject(true),
        [&](auto closed) {
          if (!std::holds_alternative<std::monostate>(closed)) {
            opened.set_value(false);
            return;
          }
          auto incomplete = files;
          incomplete.trajectories.clear();
          StartWorkspaceTask(
              workspaceTasks, runtime.Workspace().OpenProject(incomplete),
              [&](auto result) {
                if (!std::holds_alternative<workspace::WorkspaceError>(
                        result)) {
                  opened.set_value(false);
                  return;
                }
                StartWorkspaceTask(
                    workspaceTasks,
                    runtime.Workspace().OpenProject(files.project),
                    [&](auto discovered) {
                      const auto* view = std::get_if<DocumentView>(&discovered);
                      opened.set_value(view &&
                                       view->snapshot->trajectories.find(
                                           kTestTrajectoryUuid));
                    });
              });
        });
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
  choreo::async::AsyncTaskScope workspaceTasks{
      runtime.Executor(),
      [&](std::exception_ptr error) { saved.set_exception(error); }};
  runtime.Executor().Post([&] {
    StartWorkspaceTask(
        workspaceTasks, runtime.Workspace().SaveInMemoryProject(files),
        [&](auto result) {
          if (!std::holds_alternative<DocumentView>(result)) {
            saved.set_value(false);
            return;
          }
          const auto view =
              std::get<DocumentView>(runtime.Documents().GetView());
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

void TestRuntimeFailedFlush(bool discardAfterReportedFailure) {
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
    choreo::async::AsyncTaskScope workspaceTasks{
        runtime.Executor(),
        [&](std::exception_ptr error) { opened.set_exception(error); }};
    runtime.Executor().Post([&] {
      StartWorkspaceTask(
          workspaceTasks, runtime.Workspace().CloseProject(true),
          [&](auto closed) {
            if (!std::holds_alternative<std::monostate>(closed)) {
              opened.set_value(false);
              return;
            }
            StartWorkspaceTask(
                workspaceTasks, runtime.Workspace().OpenProject(files),
                [&](auto result) {
                  opened.set_value(
                      std::holds_alternative<DocumentView>(result));
                });
          });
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
    if (discardAfterReportedFailure) {
      bool failed = false;
      try {
        runtime.Stop(true);
      } catch (const std::runtime_error&) {
        failed = true;
      }
      Require(failed, "first failed flush was not reported");
      runtime.Stop(true);
      Require(!runtime.IsRunning(),
              "explicit discard did not complete shutdown");
    }
  }
  if (!discardAfterReportedFailure) {
    Require(reported.load(),
            "failed flush was not reported during destruction");
  }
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
  choreo::async::AsyncTaskScope workspaceTasks{
      runtime.Executor(),
      [&](std::exception_ptr error) { opened.set_exception(error); }};
  runtime.Executor().Post([&] {
    StartWorkspaceTask(
        workspaceTasks, runtime.Workspace().CloseProject(true),
        [&](auto closed) {
          if (!std::holds_alternative<std::monostate>(closed)) {
            opened.set_value(false);
            return;
          }
          StartWorkspaceTask(
              workspaceTasks, runtime.Workspace().OpenProject(files),
              [&](auto result) {
                opened.set_value(std::holds_alternative<DocumentView>(result));
              });
        });
  });
  Require(openedFuture.wait_for(5s) == std::future_status::ready &&
              openedFuture.get(),
          "could not open runtime trajectory project");
  std::promise<void> requested;
  auto requestedFuture = requested.get_future();
  std::promise<bool> completed;
  auto completedFuture = completed.get_future();
  runtime.Executor().Post([&] {
    StartWorkspaceTask(
        workspaceTasks,
        runtime.Workspace().DeleteTrajectory(files, kTestTrajectoryUuid),
        [&](auto result) {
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
  try {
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
      choreo::async::AsyncTaskScope closeTasks{
          automaticStop.Executor(),
          [&](std::exception_ptr error) { closed.set_exception(error); }};
      automaticStop.Executor().Post([&] {
        StartWorkspaceTask(
            closeTasks, automaticStop.Workspace().CloseProject(true),
            [&](auto result) {
              closed.set_value(std::holds_alternative<std::monostate>(result));
            });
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
    TestRuntimeFailedFlush(false);
    TestRuntimeFailedFlush(true);
    TestRuntimeStopsDuringTrajectoryChange();
    TestRuntimeTaskScope();
    TestRuntimeDrainsServiceOperations();
    TestServiceHttpAcknowledgementAndResync();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
