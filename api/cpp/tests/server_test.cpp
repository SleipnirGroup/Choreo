// Copyright (c) Choreo contributors

#include "choreo/api/server.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include "choreo/api/loop_executor.hpp"
#include "socket_test_helpers.hpp"
#include "wpi/net/EventLoopRunner.hpp"

namespace {

using choreo::test::CloseSocket;
using choreo::test::ConnectToPort;
using choreo::test::Exchange;
using choreo::test::kInvalidSocket;
using choreo::test::ReadUntil;
using choreo::test::SendAll;
using choreo::test::Socket;

coro::task<void> CaptureTimer(
    choreo::api::LoopExecutor& executor, std::chrono::milliseconds duration,
    std::stop_token stop,
    std::promise<choreo::async::CallbackResult<std::monostate>>& result) {
  try {
    result.set_value(co_await executor.Delay(duration, stop));
  } catch (...) {
    result.set_exception(std::current_exception());
  }
}

void TestLoopTimers(wpi::net::EventLoopRunner& eventLoop) {
  using namespace std::chrono_literals;
  using TimerResult = choreo::async::CallbackResult<std::monostate>;
  std::promise<TimerResult> fired;
  std::promise<TimerResult> cancelled;
  std::promise<TimerResult> negative;
  std::promise<TimerResult> abandoned;
  auto firedFuture = fired.get_future();
  auto cancelledFuture = cancelled.get_future();
  auto negativeFuture = negative.get_future();
  std::promise<void> started;
  auto startedFuture = started.get_future();
  std::promise<void> cleaned;
  auto cleanedFuture = cleaned.get_future();
  std::stop_source stop;
  std::optional<coro::task<void>> firedTask;
  std::optional<coro::task<void>> cancelledTask;
  std::optional<coro::task<void>> negativeTask;
  std::optional<coro::task<void>> abandonedTask;
  choreo::api::LoopExecutor executor{eventLoop};
  executor.Post([&] {
    firedTask.emplace(CaptureTimer(executor, 0ms, {}, fired));
    firedTask->resume();
    cancelledTask.emplace(
        CaptureTimer(executor, 1h, stop.get_token(), cancelled));
    cancelledTask->resume();
    negativeTask.emplace(CaptureTimer(executor, -1ms, {}, negative));
    negativeTask->resume();
    abandonedTask.emplace(CaptureTimer(executor, 1h, {}, abandoned));
    abandonedTask->resume();
    abandonedTask.reset();
    started.set_value();
  });
  if (startedFuture.wait_for(3s) != std::future_status::ready) {
    throw std::runtime_error("timer tasks did not start");
  }
  stop.request_stop();
  if (firedFuture.wait_for(3s) != std::future_status::ready ||
      cancelledFuture.wait_for(3s) != std::future_status::ready ||
      negativeFuture.wait_for(3s) != std::future_status::ready) {
    throw std::runtime_error("timer tasks did not finish");
  }
  const bool firedCorrectly =
      std::holds_alternative<std::monostate>(firedFuture.get());
  const bool cancelledCorrectly =
      std::holds_alternative<choreo::async::CallbackCancelled>(
          cancelledFuture.get());
  bool rejectedNegative = false;
  try {
    negativeFuture.get();
  } catch (const std::invalid_argument&) {
    rejectedNegative = true;
  }
  executor.Post([&] {
    firedTask.reset();
    cancelledTask.reset();
    negativeTask.reset();
    cleaned.set_value();
  });
  if (cleanedFuture.wait_for(3s) != std::future_status::ready ||
      !firedCorrectly || !cancelledCorrectly || !rejectedNegative) {
    throw std::runtime_error("timer completion or cancellation was wrong");
  }
}

void TestLoopExecutor(wpi::net::EventLoopRunner& eventLoop) {
  using namespace std::chrono_literals;
  std::vector<int> events;
  int errors = 0;
  bool onLoop = false;
  bool ranAfterShutdown = false;
  bool rejectedReservedShutdown = false;
  std::vector<int> reservedOrder;
  std::promise<void> reservedDone;
  std::promise<void> done;
  std::promise<void> stopped;
  choreo::api::LoopExecutor executor{eventLoop,
                                     [&](std::exception_ptr) { ++errors; }};
  auto doneFuture = done.get_future();
  executor.Post([&] {
    events.push_back(1);
    executor.Post([&] {
      events.push_back(3);
      onLoop = executor.IsCurrent();
      executor.Post([] { throw std::runtime_error("expected task failure"); });
      executor.Post([&] { done.set_value(); });
    });
    events.push_back(2);
  });
  if (doneFuture.wait_for(3s) != std::future_status::ready ||
      events != std::vector<int>{1, 2, 3} || !onLoop || errors != 1) {
    throw std::runtime_error(
        "loop executor lost ordering, affinity, or errors");
  }
  auto reservedDoneFuture = reservedDone.get_future();
  executor.Post([&] {
    auto reserved = executor.Reserve([&] { reservedOrder.push_back(2); });
    try {
      executor.ShutdownOnLoop();
    } catch (const std::logic_error&) {
      rejectedReservedShutdown = true;
    }
    executor.Post([&] { reservedOrder.push_back(1); });
    executor.PostReserved(std::move(reserved));
    executor.Post([&] {
      reservedOrder.push_back(3);
      reservedDone.set_value();
    });
  });
  if (reservedDoneFuture.wait_for(3s) != std::future_status::ready ||
      !rejectedReservedShutdown || reservedOrder != std::vector<int>{1, 2, 3}) {
    throw std::runtime_error(
        "executor did not protect or order reserved delivery");
  }
  auto stoppedFuture = stopped.get_future();
  executor.Post([&] {
    executor.Post([&] {
      executor.ShutdownOnLoop();
      stopped.set_value();
    });
    executor.Post([&] { ranAfterShutdown = true; });
  });
  if (stoppedFuture.wait_for(3s) != std::future_status::ready) {
    throw std::runtime_error("loop executor did not stop");
  }
  eventLoop.ExecSync([](wpi::net::uv::Loop&) {});
  if (ranAfterShutdown) {
    throw std::runtime_error("loop executor ran work after shutdown");
  }
  try {
    executor.Post([] {});
  } catch (const std::logic_error&) {
    return;
  }
  throw std::runtime_error("stopped loop executor accepted work");
}

std::string ReadHttpHeaders(Socket socket) {
  std::string response;
  char buffer[512];
  while (response.find("\r\n\r\n") == std::string::npos) {
    auto count = recv(socket, buffer, sizeof(buffer), 0);
    if (count <= 0) {
      break;
    }
    response.append(buffer, static_cast<std::size_t>(count));
  }
  return response;
}

}  // namespace

int main() {
#ifdef _WIN32
  WSADATA winsockData;
  if (WSAStartup(MAKEWORD(2, 2), &winsockData) != 0) {
    return EXIT_FAILURE;
  }
#endif

  std::atomic_bool callbackCalled{false};
  std::atomic_bool originProbeCalled{false};
  std::atomic_bool websocketOpened{false};
  std::promise<std::string> websocketText;
  auto websocketTextFuture = websocketText.get_future();
  std::promise<bool> sendLimitRejected;
  auto sendLimitRejectedFuture = sendLimitRejected.get_future();
  choreo::api::ServerOptions options;
  options.allowedOrigins.emplace_back("tauri://localhost");
  options.maxPendingRequests = 2;
  options.maxBufferedResponseBytes = 256;
  options.maxWebSocketMessageBytes = 4;
  options.maxBufferedWebSocketBytes = 4;
  wpi::net::EventLoopRunner eventLoop;
  TestLoopExecutor(eventLoop);
  TestLoopTimers(eventLoop);
  choreo::api::LoopExecutor executor{eventLoop};
  choreo::api::ApiServer server{eventLoop, executor, options};
  const auto staticRoot =
      std::filesystem::temp_directory_path() /
      ("choreo-api-static-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(staticRoot / "assets");
  {
    std::ofstream index{staticRoot / "index.html", std::ios::binary};
    index << "<!doctype html><title>Choreo</title>";
    std::ofstream script{staticRoot / "assets" / "app.js", std::ios::binary};
    script << "console.log('Choreo');";
    std::ofstream oversized{staticRoot / "assets" / "oversized.bin",
                            std::ios::binary};
  }
  std::filesystem::resize_file(staticRoot / "assets" / "oversized.bin",
                               64 * 1024 * 1024 + 1);
  server.RegisterStaticDirectory(staticRoot);
  server.RegisterRoute("GET", "/api/v1/projects/{projectId}",
                       [&](const choreo::api::HttpRequest& request) {
                         callbackCalled =
                             request.pathParameters.at("projectId") ==
                                 "550e8400-e29b-41d4-a716-446655440000" &&
                             request.Header("x-test") == "callback";
                         return choreo::api::HttpResponse{
                             200,
                             "application/json",
                             "{\"handled\":true,\"id\":\"" +
                                 request.pathParameters.at("projectId") + "\"}",
                             {}};
                       });
  server.RegisterRoute(
      "POST", "/api/v1/operations", [](const choreo::api::HttpRequest&) {
        return choreo::api::HttpResponse{
            202, "application/json", "{\"accepted\":true}", {}};
      });
  server.RegisterRoute(
      "POST", "/api/v1/origin-probe", [&](const choreo::api::HttpRequest&) {
        originProbeCalled = true;
        return choreo::api::HttpResponse{200, "application/json", "{}", {}};
      });
  server.RegisterRoute(
      "GET", "/api/v1/fast", [](const choreo::api::HttpRequest&) {
        return choreo::api::HttpResponse{200, "text/plain", "fast", {}};
      });
  server.RegisterRoute("GET", "/api/v1/large",
                       [](const choreo::api::HttpRequest&) {
                         return choreo::api::HttpResponse{
                             200, "text/plain", std::string(257, 'x'), {}};
                       });
  server.RegisterWebSocketRoute(
      "/api/v1/events",
      choreo::api::WebSocketCallbacks{
          [&](choreo::api::WebSocketId id, std::string_view target) {
            websocketOpened = true;
            if (target.ends_with("?send-limit")) {
              try {
                server.SendText(id, "12345");
                sendLimitRejected.set_value(false);
              } catch (const std::length_error&) {
                sendLimitRejected.set_value(true);
              }
            }
          },
          [&](choreo::api::WebSocketId, std::string_view text) {
            websocketText.set_value(std::string{text});
          },
          {}});

  std::promise<bool> rejectedLoopLifecycle;
  auto rejectedLoopLifecycleFuture = rejectedLoopLifecycle.get_future();
  executor.Post([&] {
    bool rejectedStart = false;
    bool rejectedStop = false;
    try {
      server.Start();
    } catch (const std::logic_error&) {
      rejectedStart = true;
    }
    try {
      server.Stop();
    } catch (const std::logic_error&) {
      rejectedStop = true;
    }
    rejectedLoopLifecycle.set_value(rejectedStart && rejectedStop);
  });
  if (rejectedLoopLifecycleFuture.wait_for(std::chrono::seconds{3}) !=
          std::future_status::ready ||
      !rejectedLoopLifecycleFuture.get()) {
    throw std::runtime_error("server accepted lifecycle work on its loop");
  }
  try {
    server.Start();
  } catch (...) {
#ifdef _WIN32
    WSACleanup();
#endif
    return EXIT_FAILURE;
  }
  if (server.Port() == 0) {
    server.Stop();
#ifdef _WIN32
    WSACleanup();
#endif
    return EXIT_FAILURE;
  }

  {
    choreo::api::ServerOptions conflictingOptions;
    conflictingOptions.port = server.Port();
    choreo::api::ApiServer conflictingServer{eventLoop, executor,
                                             conflictingOptions};
    bool rejected = false;
    try {
      conflictingServer.Start();
    } catch (const std::runtime_error&) {
      rejected = true;
    }
    if (!rejected || conflictingServer.IsRunning()) {
      throw std::runtime_error("server did not clean up a failed bind");
    }
  }

  const auto host = "127.0.0.1:" + std::to_string(server.Port());
  const auto origin = "http://" + host;
  const auto request =
      "GET /api/v1/projects/550e8400-e29b-41d4-a716-446655440000 HTTP/1.1\r\n"
      "Host: " +
      host + "\r\nOrigin: " + origin +
      "\r\nX-Test: callback\r\nConnection: close\r\n\r\n";
  const auto response = Exchange(server.Port(), request);
  const auto invalidHostResponse = Exchange(
      server.Port(),
      "GET /api/v1/projects/550e8400-e29b-41d4-a716-446655440000 HTTP/1.1\r\n"
      "Host: attacker.example:" +
          std::to_string(server.Port()) + "\r\nConnection: close\r\n\r\n");
  const auto invalidOriginResponse = Exchange(
      server.Port(), "POST /api/v1/origin-probe HTTP/1.1\r\nHost: " + host +
                         "\r\nOrigin: https://attacker.example\r\n"
                         "Connection: close\r\n\r\n");
  const bool invalidOriginDidNotReachHandler = !originProbeCalled;
  const auto allowedOriginResponse = Exchange(
      server.Port(), "POST /api/v1/origin-probe HTTP/1.1\r\nHost: " + host +
                         "\r\nOrigin: tauri://localhost\r\n"
                         "Connection: close\r\n\r\n");
  const auto preflightResponse = Exchange(
      server.Port(), "OPTIONS /api/v1/origin-probe HTTP/1.1\r\nHost: " + host +
                         "\r\nOrigin: tauri://localhost\r\n"
                         "Access-Control-Request-Method: POST\r\n"
                         "Connection: close\r\n\r\n");
  const auto operationResponse = Exchange(
      server.Port(), "POST /api/v1/operations HTTP/1.1\r\nHost: " + host +
                         "\r\nConnection: close\r\n\r\n");
  const auto staticIndexResponse =
      Exchange(server.Port(), "GET / HTTP/1.1\r\nHost: " + host +
                                  "\r\nConnection: close\r\n\r\n");
  const auto staticAssetResponse = Exchange(
      server.Port(), "GET /assets/app.js?v=1 HTTP/1.1\r\nHost: " + host +
                         "\r\nConnection: close\r\n\r\n");
  const auto oversizedStaticResponse = Exchange(
      server.Port(), "GET /assets/oversized.bin HTTP/1.1\r\nHost: " + host +
                         "\r\nConnection: close\r\n\r\n");
  std::filesystem::resize_file(staticRoot / "assets" / "oversized.bin",
                               64 * 1024 * 1024);
  bool staticBoundaryAccepted = false;
  {
    choreo::api::ApiServer limitServer{eventLoop, executor};
    limitServer.RegisterStaticDirectory(staticRoot);
    limitServer.Start();
    const auto limitHost = "127.0.0.1:" + std::to_string(limitServer.Port());
    const auto response =
        Exchange(limitServer.Port(),
                 "GET /assets/oversized.bin HTTP/1.1\r\nHost: " + limitHost +
                     "\r\nConnection: close\r\n\r\n");
    const auto body = response.find("\r\n\r\n");
    staticBoundaryAccepted =
        response.find("HTTP/1.1 200 OK") != std::string::npos &&
        body != std::string::npos &&
        response.size() - body - 4 == 64 * 1024 * 1024;
    limitServer.Stop();
  }
  const auto spaFallbackResponse =
      Exchange(server.Port(), "GET /editor/path HTTP/1.1\r\nHost: " + host +
                                  "\r\nConnection: close\r\n\r\n");
  const auto missingAssetResponse = Exchange(
      server.Port(), "GET /assets/missing.js HTTP/1.1\r\nHost: " + host +
                         "\r\nConnection: close\r\n\r\n");
  const auto apiFallbackResponse =
      Exchange(server.Port(), "GET /api/v1/unknown HTTP/1.1\r\nHost: " + host +
                                  "\r\nConnection: close\r\n\r\n");
  const auto traversalResponse = Exchange(
      server.Port(), "GET /%2e%2e/secret.txt HTTP/1.1\r\nHost: " + host +
                         "\r\nConnection: close\r\n\r\n");
  const auto malformedPathResponse =
      Exchange(server.Port(), "GET /assets/%GG.js HTTP/1.1\r\nHost: " + host +
                                  "\r\nConnection: close\r\n\r\n");
  const auto staticPostResponse =
      Exchange(server.Port(), "POST /assets/app.js HTTP/1.1\r\nHost: " + host +
                                  "\r\nConnection: close\r\n\r\n");
  const auto pipelinedResponse =
      Exchange(server.Port(), "GET / HTTP/1.1\r\nHost: " + host + "\r\n\r\n" +
                                  "GET /api/v1/fast HTTP/1.1\r\nHost: " + host +
                                  "\r\nConnection: close\r\n\r\n");
  const auto overloadedResponse =
      Exchange(server.Port(),
               "GET / HTTP/1.1\r\nHost: " + host + "\r\n\r\n" +
                   "GET / HTTP/1.1\r\nHost: " + host + "\r\n\r\n" +
                   "GET /api/v1/fast HTTP/1.1\r\nHost: " + host + "\r\n\r\n");
  const auto oversizedResponse =
      Exchange(server.Port(), "GET /api/v1/large HTTP/1.1\r\nHost: " + host +
                                  "\r\nConnection: close\r\n\r\n");
  Socket upgraded = ConnectToPort(server.Port());
  const std::string earlyFrame{"\x81\x82\x01\x02\x03\x04\x49\x6b", 8};
  const auto pipelinedUpgrade =
      "GET / HTTP/1.1\r\nHost: " + host + "\r\n\r\n" +
      "GET /api/v1/events HTTP/1.1\r\nHost: " + host +
      "\r\nOrigin: tauri://localhost\r\nUpgrade: websocket\r\n"
      "Connection: Upgrade\r\n"
      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
      "Sec-WebSocket-Version: 13\r\n\r\n" +
      earlyFrame;
  const bool pipelinedUpgradeSent =
      upgraded != kInvalidSocket && SendAll(upgraded, pipelinedUpgrade);
  const auto pipelinedUpgradeResponse =
      pipelinedUpgradeSent ? ReadUntil(upgraded, "101 Switching Protocols")
                           : std::string{};
  const bool receivedEarlyFrame =
      websocketTextFuture.wait_for(std::chrono::seconds{3}) ==
          std::future_status::ready &&
      websocketTextFuture.get() == "Hi";
  if (upgraded != kInvalidSocket) {
    CloseSocket(upgraded);
  }

  Socket websocket = ConnectToPort(server.Port());
  if (websocket == kInvalidSocket) {
    server.Stop();
#ifdef _WIN32
    WSACleanup();
#endif
    return EXIT_FAILURE;
  }
  const auto invalidHandshake =
      "GET /api/v1/events HTTP/1.1\r\n"
      "Host: attacker.example:" +
      std::to_string(server.Port()) +
      "\r\nOrigin: http://attacker.example:" + std::to_string(server.Port()) +
      "\r\n"
      "Upgrade: websocket\r\n"
      "Connection: Upgrade\r\n"
      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
      "Sec-WebSocket-Version: 13\r\n\r\n";
  const bool invalidHandshakeSent = SendAll(websocket, invalidHandshake);
  const auto invalidHandshakeResponse = ReadHttpHeaders(websocket);
  CloseSocket(websocket);

  websocket = ConnectToPort(server.Port());
  if (websocket == kInvalidSocket) {
    server.Stop();
#ifdef _WIN32
    WSACleanup();
#endif
    return EXIT_FAILURE;
  }
  const auto allowedHandshake =
      "GET /api/v1/events HTTP/1.1\r\n"
      "Host: " +
      host +
      "\r\nOrigin: tauri://localhost\r\n"
      "Upgrade: websocket\r\n"
      "Connection: Upgrade\r\n"
      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
      "Sec-WebSocket-Version: 13\r\n\r\n";
  const bool handshakeSent = SendAll(websocket, allowedHandshake);
  const auto handshakeResponse = ReadHttpHeaders(websocket);
  CloseSocket(websocket);
  Socket sendLimitSocket = ConnectToPort(server.Port());
  const auto sendLimitHandshake =
      "GET /api/v1/events?send-limit HTTP/1.1\r\nHost: " + host +
      "\r\nOrigin: tauri://localhost\r\nUpgrade: websocket\r\n"
      "Connection: Upgrade\r\n"
      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
      "Sec-WebSocket-Version: 13\r\n\r\n";
  const bool sendLimitSent = sendLimitSocket != kInvalidSocket &&
                             SendAll(sendLimitSocket, sendLimitHandshake);
  const bool sendLimitRejectedAsExpected =
      sendLimitRejectedFuture.wait_for(std::chrono::seconds{3}) ==
          std::future_status::ready &&
      sendLimitRejectedFuture.get();
  if (sendLimitSocket != kInvalidSocket) {
    CloseSocket(sendLimitSocket);
  }
  Socket receiveLimitSocket = ConnectToPort(server.Port());
  const std::string oversizedFrame{
      "\x81\x85\x01\x02\x03\x04\x30\x30\x30\x30\x34", 11};
  const bool receiveLimitSent =
      receiveLimitSocket != kInvalidSocket &&
      SendAll(receiveLimitSocket, allowedHandshake + oversizedFrame);
  const std::string tooLargeCode{"\x03\xf1", 2};
  const auto receiveLimitResponse =
      receiveLimitSent ? ReadUntil(receiveLimitSocket, tooLargeCode)
                       : std::string{};
  if (receiveLimitSocket != kInvalidSocket) {
    CloseSocket(receiveLimitSocket);
  }
  std::promise<void> loopBlocked;
  auto loopBlockedFuture = loopBlocked.get_future();
  std::promise<void> releaseLoop;
  auto releaseLoopFuture = releaseLoop.get_future();
  executor.Post([&] {
    loopBlocked.set_value();
    releaseLoopFuture.wait();
  });
  const bool blocked = loopBlockedFuture.wait_for(std::chrono::seconds{3}) ==
                       std::future_status::ready;
  bool queuedSendRejected = false;
  if (blocked) {
    server.SendText(0, "aa");
    server.SendText(0, "bb");
    try {
      server.SendText(0, "c");
    } catch (const std::length_error&) {
      queuedSendRejected = true;
    }
  }
  releaseLoop.set_value();
  server.Stop();
  std::filesystem::remove_all(staticRoot);

  choreo::api::ServerOptions invalidBindOptions;
  invalidBindOptions.bindAddress = "0.0.0.0";
  choreo::api::ApiServer invalidBindServer{invalidBindOptions};
  bool invalidBindRejected = false;
  try {
    invalidBindServer.Start();
  } catch (const std::invalid_argument&) {
    invalidBindRejected = true;
  }
#ifdef _WIN32
  WSACleanup();
#endif

  return callbackCalled && originProbeCalled &&
                 invalidOriginDidNotReachHandler && invalidBindRejected &&
                 invalidHandshakeSent && handshakeSent && websocketOpened &&
                 pipelinedResponse.find("<!doctype html>") !=
                     std::string::npos &&
                 pipelinedResponse.find("fast") != std::string::npos &&
                 pipelinedResponse.find("<!doctype html>") <
                     pipelinedResponse.find("fast") &&
                 overloadedResponse.find("503 Service Unavailable") !=
                     std::string::npos &&
                 overloadedResponse.find("<!doctype html>") <
                     overloadedResponse.find("503 Service Unavailable") &&
                 oversizedResponse.find("503 Service Unavailable") !=
                     std::string::npos &&
                 oversizedResponse.find(std::string(257, 'x')) ==
                     std::string::npos &&
                 sendLimitSent && sendLimitRejectedAsExpected &&
                 receiveLimitSent &&
                 receiveLimitResponse.find(tooLargeCode) != std::string::npos &&
                 blocked && queuedSendRejected && pipelinedUpgradeSent &&
                 receivedEarlyFrame &&
                 pipelinedUpgradeResponse.find("<!doctype html>") !=
                     std::string::npos &&
                 pipelinedUpgradeResponse.find("<!doctype html>") <
                     pipelinedUpgradeResponse.find("101 Switching Protocols") &&
                 response.find("HTTP/1.1 200 OK") != std::string::npos &&
                 response.find("\"handled\":true") != std::string::npos &&
                 response.find("Access-Control-Allow-Origin: " + origin) !=
                     std::string::npos &&
                 invalidHostResponse.find("HTTP/1.1 403 Forbidden") !=
                     std::string::npos &&
                 invalidOriginResponse.find("HTTP/1.1 403 Forbidden") !=
                     std::string::npos &&
                 invalidOriginResponse.find("ORIGIN_NOT_ALLOWED") !=
                     std::string::npos &&
                 allowedOriginResponse.find("HTTP/1.1 200 OK") !=
                     std::string::npos &&
                 allowedOriginResponse.find(
                     "Access-Control-Allow-Origin: tauri://localhost") !=
                     std::string::npos &&
                 preflightResponse.find("HTTP/1.1 204") != std::string::npos &&
                 preflightResponse.find(
                     "Access-Control-Allow-Origin: tauri://localhost") !=
                     std::string::npos &&
                 operationResponse.find("HTTP/1.1 202 Accepted") !=
                     std::string::npos &&
                 operationResponse.find("\"accepted\":true") !=
                     std::string::npos &&
                 staticIndexResponse.find("HTTP/1.1 200 OK") !=
                     std::string::npos &&
                 staticIndexResponse.find(
                     "Content-Type: text/html; charset=utf-8") !=
                     std::string::npos &&
                 staticIndexResponse.find("<title>Choreo</title>") !=
                     std::string::npos &&
                 staticAssetResponse.find(
                     "Content-Type: text/javascript; charset=utf-8") !=
                     std::string::npos &&
                 staticAssetResponse.find("console.log('Choreo')") !=
                     std::string::npos &&
                 oversizedStaticResponse.find("HTTP/1.1 404 Not Found") !=
                     std::string::npos &&
                 staticBoundaryAccepted &&
                 spaFallbackResponse.find("<title>Choreo</title>") !=
                     std::string::npos &&
                 missingAssetResponse.find("HTTP/1.1 404 Not Found") !=
                     std::string::npos &&
                 apiFallbackResponse.find("HTTP/1.1 404 Not Found") !=
                     std::string::npos &&
                 traversalResponse.find("HTTP/1.1 400 Bad Request") !=
                     std::string::npos &&
                 malformedPathResponse.find("HTTP/1.1 400 Bad Request") !=
                     std::string::npos &&
                 staticPostResponse.find("HTTP/1.1 405 Method Not Allowed") !=
                     std::string::npos &&
                 invalidHandshakeResponse.find("101 Switching Protocols") ==
                     std::string::npos &&
                 handshakeResponse.find("101 Switching Protocols") !=
                     std::string::npos
             ? EXIT_SUCCESS
             : EXIT_FAILURE;
}
