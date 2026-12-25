// Copyright (c) Choreo contributors

#include "choreo/api/server.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <deque>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif

#include <llhttp.h>

#include "choreo/api/loop_executor.hpp"
#include "choreo/async/task_scope.hpp"
#include "choreo/async/worker_pool.hpp"
#include "wpi/net/EventLoopRunner.hpp"
#include "wpi/net/HttpServerConnection.hpp"
#include "wpi/net/WebSocket.hpp"
#include "wpi/net/uv/Buffer.hpp"
#include "wpi/net/uv/Tcp.hpp"
#include "wpi/util/fmt/raw_ostream.hpp"
#include "wpi/util/json.hpp"
#include "wpi/util/print.hpp"
#include "wpi/util/raw_ostream.hpp"

namespace choreo::api {
namespace {

std::string Lower(std::string_view value) {
  std::string result{value};
  std::transform(result.begin(), result.end(), result.begin(), [](char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  });
  return result;
}

std::string Upper(std::string_view value) {
  std::string result{value};
  std::transform(result.begin(), result.end(), result.begin(), [](char c) {
    return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  });
  return result;
}

std::string_view PathOnly(std::string_view target) {
  auto query = target.find('?');
  if (query != std::string_view::npos) {
    target = target.substr(0, query);
  }
  return target;
}

std::string_view ReasonPhrase(int status) {
  switch (status) {
    case 200:
      return "OK";
    case 201:
      return "Created";
    case 202:
      return "Accepted";
    case 204:
      return "No Content";
    case 400:
      return "Bad Request";
    case 403:
      return "Forbidden";
    case 404:
      return "Not Found";
    case 405:
      return "Method Not Allowed";
    case 409:
      return "Conflict";
    case 413:
      return "Content Too Large";
    case 500:
      return "Internal Server Error";
    case 503:
      return "Service Unavailable";
    default:
      return "Response";
  }
}

bool IsToken(std::string_view value) {
  if (value.empty()) {
    return false;
  }
  return std::all_of(value.begin(), value.end(), [](unsigned char c) {
    return std::isalnum(c) != 0 || c == '!' || c == '#' || c == '$' ||
           c == '%' || c == '&' || c == '\'' || c == '*' || c == '+' ||
           c == '-' || c == '.' || c == '^' || c == '_' || c == '`' ||
           c == '|' || c == '~';
  });
}

bool HasHeaderInjection(std::string_view value) {
  return value.find('\r') != std::string_view::npos ||
         value.find('\n') != std::string_view::npos;
}

bool ParseIPv4Address(std::string_view address, in_addr& parsed) {
  const std::string addressString{address};
#ifdef _WIN32
  return InetPtonA(AF_INET, addressString.c_str(), &parsed) == 1;
#else
  return inet_pton(AF_INET, addressString.c_str(), &parsed) == 1;
#endif
}

bool IsLoopbackAddress(const in_addr& address) {
  return (ntohl(address.s_addr) >> 24) == 127;
}

std::vector<std::string_view> PathSegments(std::string_view path) {
  std::vector<std::string_view> result;
  if (path.empty() || path.front() != '/') {
    return result;
  }
  std::size_t start = 1;
  while (start < path.size()) {
    auto end = path.find('/', start);
    if (end == std::string_view::npos) {
      end = path.size();
    }
    result.emplace_back(path.substr(start, end - start));
    start = end + 1;
  }
  return result;
}

bool IsPathTemplateValid(std::string_view path) {
  if (path.empty() || path.front() != '/' || path.find('?') != path.npos) {
    return false;
  }
  for (auto segment : PathSegments(path)) {
    auto open = segment.find('{');
    auto close = segment.find('}');
    if (open == segment.npos && close == segment.npos) {
      continue;
    }
    if (open != 0 || close != segment.size() - 1 || close <= open + 1 ||
        segment.find('{', 1) != segment.npos ||
        segment.find('}', close + 1) != segment.npos) {
      return false;
    }
  }
  return true;
}

bool MatchPath(std::string_view route, std::string_view path,
               std::map<std::string, std::string, std::less<>>& parameters) {
  auto routeSegments = PathSegments(route);
  auto pathSegments = PathSegments(path);
  if (routeSegments.size() != pathSegments.size()) {
    return false;
  }
  for (std::size_t index = 0; index < routeSegments.size(); ++index) {
    auto routeSegment = routeSegments[index];
    auto pathSegment = pathSegments[index];
    if (routeSegment.size() > 2 && routeSegment.front() == '{' &&
        routeSegment.back() == '}') {
      if (pathSegment.empty()) {
        return false;
      }
      parameters.emplace(
          std::string{routeSegment.substr(1, routeSegment.size() - 2)},
          std::string{pathSegment});
    } else if (routeSegment != pathSegment) {
      return false;
    }
  }
  return true;
}

HttpResponse ErrorResponse(int status, std::string_view code,
                           std::string_view message) {
  HttpResponse response;
  response.status = status;
  response.body =
      wpi::util::json::object("code", code, "message", message).to_string();
  return response;
}

int HexValue(char character) {
  if (character >= '0' && character <= '9') {
    return character - '0';
  }
  if (character >= 'a' && character <= 'f') {
    return character - 'a' + 10;
  }
  if (character >= 'A' && character <= 'F') {
    return character - 'A' + 10;
  }
  return -1;
}

std::optional<std::string> DecodeStaticPath(std::string_view path) {
  if (path.empty() || path.front() != '/') {
    return std::nullopt;
  }
  path.remove_prefix(1);
  std::string decoded;
  decoded.reserve(path.size());
  for (std::size_t index = 0; index < path.size(); ++index) {
    char character = path[index];
    if (character == '%') {
      if (index + 2 >= path.size()) {
        return std::nullopt;
      }
      const auto high = HexValue(path[index + 1]);
      const auto low = HexValue(path[index + 2]);
      if (high < 0 || low < 0) {
        return std::nullopt;
      }
      character = static_cast<char>((high << 4) | low);
      index += 2;
    }
    if (character == '\\' || character == '\0' || character == ':' ||
        static_cast<unsigned char>(character) < 0x20) {
      return std::nullopt;
    }
    decoded.push_back(character);
  }
  std::size_t start = 0;
  while (start <= decoded.size()) {
    auto end = decoded.find('/', start);
    if (end == std::string::npos) {
      end = decoded.size();
    }
    const auto segment = std::string_view{decoded}.substr(start, end - start);
    if (segment == "." || segment == "..") {
      return std::nullopt;
    }
    if (end == decoded.size()) {
      break;
    }
    start = end + 1;
  }
  return decoded;
}

std::string ContentType(const std::filesystem::path& path) {
  auto extension = Lower(path.extension().string());
  if (extension == ".html") {
    return "text/html; charset=utf-8";
  }
  if (extension == ".js" || extension == ".mjs") {
    return "text/javascript; charset=utf-8";
  }
  if (extension == ".css") {
    return "text/css; charset=utf-8";
  }
  if (extension == ".json" || extension == ".map") {
    return "application/json";
  }
  if (extension == ".svg") {
    return "image/svg+xml";
  }
  if (extension == ".png") {
    return "image/png";
  }
  if (extension == ".jpg" || extension == ".jpeg") {
    return "image/jpeg";
  }
  if (extension == ".gif") {
    return "image/gif";
  }
  if (extension == ".ico") {
    return "image/x-icon";
  }
  if (extension == ".woff2") {
    return "font/woff2";
  }
  if (extension == ".txt") {
    return "text/plain; charset=utf-8";
  }
  return "application/octet-stream";
}

bool IsWithinDirectory(const std::filesystem::path& root,
                       const std::filesystem::path& candidate) {
  const auto relative = candidate.lexically_relative(root);
  return !relative.empty() && !relative.is_absolute() &&
         *relative.begin() != "..";
}

HttpResponse ServeStaticFile(const std::filesystem::path& root,
                             const HttpRequest& request) {
  if (request.path.starts_with("/api/")) {
    return ErrorResponse(404, "RESOURCE_NOT_FOUND", "Route was not found");
  }
  if (request.method != "GET") {
    return ErrorResponse(405, "METHOD_NOT_ALLOWED", "Method is not allowed");
  }
  const auto decodedPath = DecodeStaticPath(request.path);
  if (!decodedPath) {
    return ErrorResponse(400, "INVALID_PATH", "Static path is invalid");
  }
  std::filesystem::path relativePath{*decodedPath};
  if (decodedPath->empty() || relativePath.extension().empty()) {
    relativePath = "index.html";
  } else if (decodedPath->back() == '/') {
    relativePath /= "index.html";
  }
  std::error_code error;
  const auto candidate = std::filesystem::canonical(root / relativePath, error);
  if (error || !IsWithinDirectory(root, candidate) ||
      !std::filesystem::is_regular_file(candidate, error) || error) {
    return ErrorResponse(404, "RESOURCE_NOT_FOUND", "File was not found");
  }
  constexpr std::uintmax_t kMaximumStaticFileBytes = 64 * 1024 * 1024;
  const auto size = std::filesystem::file_size(candidate, error);
  if (error || size > kMaximumStaticFileBytes) {
    return ErrorResponse(404, "RESOURCE_NOT_FOUND", "File was not found");
  }
  std::ifstream input{candidate, std::ios::binary};
  if (!input) {
    return ErrorResponse(404, "RESOURCE_NOT_FOUND", "File was not found");
  }
  std::string body(static_cast<std::size_t>(size), '\0');
  input.read(body.data(), static_cast<std::streamsize>(body.size()));
  if (input.bad() || static_cast<std::uintmax_t>(input.gcount()) != size ||
      input.peek() != std::char_traits<char>::eof() || input.bad()) {
    return ErrorResponse(500, "FILE_READ_FAILED", "Could not read UI asset");
  }
  return HttpResponse{200, ContentType(candidate), std::move(body), {}};
}

}  // namespace

std::string_view HttpRequest::Header(std::string_view name) const {
  auto it = headers.find(Lower(name));
  if (it == headers.end()) {
    return {};
  }
  return it->second;
}

struct ApiServer::Impl : public std::enable_shared_from_this<ApiServer::Impl> {
  struct Route {
    std::string method;
    std::string pathTemplate;
    HttpHandler handler;
  };

  void RegisterNotFoundHandler(HttpHandler handler) {
    std::scoped_lock lock{registrationMutex};
    if (running) {
      throw std::logic_error("routes must be registered before server start");
    }
    if (!handler) {
      throw std::invalid_argument("not-found handler must not be empty");
    }
    if (notFoundHandler || staticRoot) {
      throw std::invalid_argument("not-found handler is already registered");
    }
    notFoundHandler = std::move(handler);
  }

  void RegisterStaticDirectory(std::filesystem::path root) {
    std::error_code error;
    root = std::filesystem::canonical(root, error);
    if (error || !std::filesystem::is_directory(root, error) || error) {
      throw std::invalid_argument("static root must be an existing directory");
    }
    std::scoped_lock lock{registrationMutex};
    if (running) {
      throw std::logic_error("routes must be registered before server start");
    }
    if (notFoundHandler || staticRoot) {
      throw std::invalid_argument("not-found handler is already registered");
    }
    staticRoot = std::move(root);
  }

  struct WebSocketRoute {
    std::string path;
    WebSocketCallbacks callbacks;
  };

  struct WebSocketSession {
    std::string path;
    std::shared_ptr<wpi::net::WebSocket> socket;
    WebSocketCallbacks callbacks;
    std::size_t bufferedBytes = 0;
    std::size_t pendingMessages = 0;
  };

  struct SendBudget {
    std::mutex mutex;
    std::size_t bytes = 0;
    std::size_t messages = 0;
  };

  struct SendReservation {
    std::shared_ptr<SendBudget> budget;
    std::size_t bytes;

    ~SendReservation() {
      std::scoped_lock lock{budget->mutex};
      budget->bytes -= bytes;
      --budget->messages;
    }
  };

  struct ClientConnection;

  explicit Impl(ServerOptions optionsIn)
      : options{std::move(optionsIn)},
        ownedRunner{std::make_unique<wpi::net::EventLoopRunner>()},
        runner{ownedRunner.get()},
        ownedExecutor{std::make_unique<LoopExecutor>(*runner)},
        executor{ownedExecutor.get()} {}

  Impl(wpi::net::EventLoopRunner& eventLoop, ServerOptions optionsIn)
      : options{std::move(optionsIn)},
        runner{&eventLoop},
        ownedExecutor{std::make_unique<LoopExecutor>(eventLoop)},
        executor{ownedExecutor.get()} {}

  Impl(wpi::net::EventLoopRunner& eventLoop, LoopExecutor& suppliedExecutor,
       ServerOptions optionsIn)
      : options{std::move(optionsIn)},
        runner{&eventLoop},
        executor{&suppliedExecutor} {}

  void RegisterRoute(std::string method, std::string pathTemplate,
                     HttpHandler handler) {
    std::scoped_lock lock{registrationMutex};
    if (running) {
      throw std::logic_error("routes must be registered before server start");
    }
    method = Upper(method);
    if (!IsToken(method) || !IsPathTemplateValid(pathTemplate) || !handler) {
      throw std::invalid_argument("invalid HTTP route registration");
    }
    auto duplicate =
        std::find_if(routes.begin(), routes.end(), [&](const Route& route) {
          return route.method == method && route.pathTemplate == pathTemplate;
        });
    if (duplicate != routes.end()) {
      throw std::invalid_argument("HTTP route is already registered");
    }
    routes.push_back(
        Route{std::move(method), std::move(pathTemplate), std::move(handler)});
  }

  void RegisterWebSocketRoute(std::string path, WebSocketCallbacks callbacks) {
    std::scoped_lock lock{registrationMutex};
    if (running) {
      throw std::logic_error("routes must be registered before server start");
    }
    if (!IsPathTemplateValid(path) || path.find('{') != path.npos) {
      throw std::invalid_argument("invalid WebSocket route");
    }
    auto duplicate = std::find_if(
        websocketRoutes.begin(), websocketRoutes.end(),
        [&](const WebSocketRoute& route) { return route.path == path; });
    if (duplicate != websocketRoutes.end()) {
      throw std::invalid_argument("WebSocket route is already registered");
    }
    websocketRoutes.push_back(
        WebSocketRoute{std::move(path), std::move(callbacks)});
  }

  void Start() {
    if (executor->IsCurrent()) {
      throw std::logic_error("API server must start off its event loop");
    }
    std::scoped_lock lifecycleLock{lifecycleMutex};
    std::scoped_lock registrationLock{registrationMutex};
    if (running) {
      throw std::logic_error("API server is already running");
    }
    if (options.maxPendingRequests == 0) {
      throw std::invalid_argument("pending request limit must be nonzero");
    }
    if (options.maxPendingWebSocketMessages == 0) {
      throw std::invalid_argument("pending WebSocket limit must be nonzero");
    }
    in_addr requestedAddress{};
    if (!ParseIPv4Address(options.bindAddress, requestedAddress) ||
        !IsLoopbackAddress(requestedAddress)) {
      throw std::invalid_argument(
          "API server must bind to an IPv4 loopback address");
    }

    workers = std::make_unique<choreo::async::WorkerPool>(2, 64);
    std::string setupError;
    std::exception_ptr initializationError;
    std::uint16_t boundPort = 0;
    std::string boundHost;
    runner->ExecSync([&](wpi::net::uv::Loop& loop) {
      try {
        requestScope = std::make_unique<choreo::async::AsyncTaskScope>(
            *executor, [](std::exception_ptr error) {
              try {
                std::rethrow_exception(error);
              } catch (const std::exception& exception) {
                std::cerr << "API task failed: " << exception.what() << '\n';
              } catch (...) {
                std::cerr << "API task failed with an unknown exception\n";
              }
            });
        listener = wpi::net::uv::Tcp::Create(loop);
        if (!listener) {
          setupError = "failed to create TCP listener";
          return;
        }
        auto errorConnection = listener->error.connect_connection(
            [&](wpi::net::uv::Error error) { setupError = error.str(); });
        listener->Bind(options.bindAddress, options.port);
        if (setupError.empty()) {
          listener->connection.connect([this] { AcceptConnection(); });
          listener->Listen();
        }
        if (!setupError.empty()) {
          listener->Close();
          listener.reset();
          return;
        }
        auto address = listener->GetSock();
        if (address.ss_family != AF_INET) {
          setupError = "API server must bind an IPv4 loopback address";
          listener->Close();
          listener.reset();
          return;
        }
        const auto* ipv4Address =
            reinterpret_cast<const sockaddr_in*>(&address);
        if (!IsLoopbackAddress(ipv4Address->sin_addr) ||
            ipv4Address->sin_addr.s_addr != requestedAddress.s_addr) {
          setupError = "API server must bind its configured loopback address";
          listener->Close();
          listener.reset();
          return;
        }
        boundPort = ntohs(ipv4Address->sin_port);
        if (boundPort == 0) {
          setupError = "failed to determine bound API port";
          listener->Close();
          listener.reset();
          return;
        }
        boundHost = options.bindAddress + ":" + std::to_string(boundPort);
      } catch (...) {
        initializationError = std::current_exception();
        if (listener) {
          listener->Close();
          listener.reset();
        }
      }
    });
    if (initializationError || !setupError.empty()) {
      requestScope.reset();
      workers->Join();
      workers.reset();
    }
    if (initializationError) {
      std::rethrow_exception(initializationError);
    }
    if (!setupError.empty()) {
      throw std::runtime_error("failed to start API server: " + setupError);
    }
    port = boundPort;
    expectedHost = std::move(boundHost);
    running = true;
  }

  void Stop() {
    if (executor->IsCurrent()) {
      throw std::logic_error("API server must stop off its event loop");
    }
    std::scoped_lock lifecycleLock{lifecycleMutex};
    if (!running) {
      return;
    }
    std::promise<void> drained;
    auto drainedFuture = drained.get_future();
    std::optional<coro::task<void>> join;
    runner->ExecSync([this, &drained, &join](wpi::net::uv::Loop&) {
      if (listener) {
        listener->Close();
        listener.reset();
      }
      std::vector<std::shared_ptr<wpi::net::WebSocket>> sockets;
      sockets.reserve(websocketSessions.size());
      for (auto& [id, session] : websocketSessions) {
        sockets.push_back(session.socket);
      }
      websocketSessions.clear();
      for (const auto& socket : sockets) {
        socket->Close(1001, "server stopping");
      }
      for (auto& weakConnection : connections) {
        if (auto connection = weakConnection.lock()) {
          connection->Close();
        }
      }
      connections.clear();
      requestScope->Close(true);
      join.emplace(JoinRequests(*requestScope, drained));
      join->resume();
    });
    drainedFuture.get();
    runner->ExecSync([this, &join](wpi::net::uv::Loop&) {
      join.reset();
      requestScope.reset();
    });
    workers->Join();
    workers.reset();
    port = 0;
    running = false;
  }

  static coro::task<void> JoinRequests(choreo::async::AsyncTaskScope& scope,
                                       std::promise<void>& drained) {
    try {
      co_await scope.Join();
      drained.set_value();
    } catch (...) {
      drained.set_exception(std::current_exception());
    }
  }

  void AcceptConnection() {
    if (!listener) {
      return;
    }
    auto stream = listener->Accept();
    if (!stream) {
      return;
    }
    stream->error.connect([stream](wpi::net::uv::Error) { stream->Close(); });
    auto connection = std::make_shared<ClientConnection>(
        stream, weak_from_this(), options.maxBodyBytes,
        options.maxPendingRequests);
    stream->SetData(connection);
    connections.emplace_back(connection);
    std::erase_if(connections, [](const auto& weak) { return weak.expired(); });
  }

  coro::task<HttpResponse> Dispatch(HttpRequest request, std::stop_token stop) {
    const auto host = request.Header("host");
    if (!IsHostAllowed(host)) {
      co_return ErrorResponse(403, "HOST_NOT_ALLOWED",
                              "Host does not match the bound loopback address");
    }
    const auto origin = request.Header("origin");
    if (!origin.empty() && !IsOriginAllowed(origin, host)) {
      co_return ErrorResponse(403, "ORIGIN_NOT_ALLOWED",
                              "Origin is not allowed");
    }

    if (request.method == "OPTIONS") {
      HttpResponse response;
      response.status = 204;
      response.contentType = "text/plain";
      response.headers.emplace("Access-Control-Allow-Methods",
                               "GET, POST, PATCH, DELETE, OPTIONS");
      response.headers.emplace("Access-Control-Allow-Headers",
                               "Content-Type, If-Match, Idempotency-Key");
      co_return response;
    }

    const Route* pathMatch = nullptr;
    for (const auto& route : routes) {
      std::map<std::string, std::string, std::less<>> parameters;
      if (!MatchPath(route.pathTemplate, request.path, parameters)) {
        continue;
      }
      pathMatch = &route;
      if (route.method == request.method) {
        request.pathParameters = std::move(parameters);
        try {
          co_return route.handler(request);
        } catch (const std::exception& error) {
          std::cerr << "HTTP request handler failed: " << error.what() << '\n';
          co_return ErrorResponse(500, "INTERNAL_ERROR",
                                  "Request handler failed");
        } catch (...) {
          std::cerr << "HTTP request handler failed\n";
          co_return ErrorResponse(500, "INTERNAL_ERROR",
                                  "Request handler failed");
        }
      }
    }
    if (pathMatch) {
      HttpResponse response =
          ErrorResponse(405, "METHOD_NOT_ALLOWED", "Method is not allowed");
      std::set<std::string> methods;
      for (const auto& route : routes) {
        std::map<std::string, std::string, std::less<>> ignored;
        if (MatchPath(route.pathTemplate, request.path, ignored)) {
          methods.insert(route.method);
        }
      }
      std::string allow;
      for (const auto& method : methods) {
        if (!allow.empty()) {
          allow += ", ";
        }
        allow += method;
      }
      response.headers.emplace("Allow", std::move(allow));
      co_return response;
    }
    if (notFoundHandler) {
      try {
        co_return notFoundHandler(request);
      } catch (const std::exception& error) {
        std::cerr << "HTTP not-found handler failed: " << error.what() << '\n';
        co_return ErrorResponse(500, "INTERNAL_ERROR",
                                "Not-found handler failed");
      } catch (...) {
        std::cerr << "HTTP not-found handler failed\n";
        co_return ErrorResponse(500, "INTERNAL_ERROR",
                                "Not-found handler failed");
      }
    }
    if (staticRoot) {
      try {
        auto outcome = co_await workers->Execute(
            *executor, stop,
            [root = *staticRoot, request = std::move(request)] {
              return std::make_shared<HttpResponse>(
                  ServeStaticFile(root, request));
            });
        if (const auto* failure =
                std::get_if<choreo::async::CallbackFailure>(&outcome)) {
          std::rethrow_exception(failure->Error());
        }
        if (std::holds_alternative<choreo::async::CallbackCancelled>(outcome)) {
          co_return ErrorResponse(503, "SERVER_STOPPING",
                                  "API server is stopping");
        }
        co_return std::move(*std::get<std::shared_ptr<HttpResponse>>(outcome));
      } catch (const choreo::async::WorkerQueueFull&) {
        co_return ErrorResponse(503, "SERVER_BUSY",
                                "Static file worker is busy");
      } catch (const choreo::async::WorkerPoolClosed&) {
        co_return ErrorResponse(503, "SERVER_STOPPING",
                                "API server is stopping");
      } catch (const std::exception& error) {
        std::cerr << "Static file read failed: " << error.what() << '\n';
        co_return ErrorResponse(500, "INTERNAL_ERROR",
                                "Static file read failed");
      }
    }
    co_return ErrorResponse(404, "RESOURCE_NOT_FOUND", "Route was not found");
  }

  bool IsHostAllowed(std::string_view host) const {
    return !expectedHost.empty() && host == expectedHost;
  }

  bool IsOriginAllowed(std::string_view origin, std::string_view host) const {
    if (!IsHostAllowed(host)) {
      return false;
    }
    if (origin.empty()) {
      return true;
    }
    if (HasHeaderInjection(origin)) {
      return false;
    }
    if (!host.empty() &&
        (origin == std::string{"http://"} + std::string{host} ||
         origin == std::string{"https://"} + std::string{host})) {
      return true;
    }
    return std::find(options.allowedOrigins.begin(),
                     options.allowedOrigins.end(),
                     origin) != options.allowedOrigins.end();
  }

  const WebSocketRoute* FindWebSocketRoute(std::string_view path) const {
    auto it = std::find_if(
        websocketRoutes.begin(), websocketRoutes.end(),
        [&](const WebSocketRoute& route) { return route.path == path; });
    return it == websocketRoutes.end() ? nullptr : &*it;
  }

  WebSocketId AddWebSocket(std::string path,
                           std::shared_ptr<wpi::net::WebSocket> socket,
                           WebSocketCallbacks callbacks) {
    auto id = nextWebSocketId.fetch_add(1);
    websocketSessions.emplace(
        id, WebSocketSession{std::move(path), std::move(socket),
                             std::move(callbacks)});
    return id;
  }

  void RemoveWebSocket(WebSocketId id) { websocketSessions.erase(id); }

  std::shared_ptr<SendReservation> ReserveSend(std::size_t bytes) {
    std::scoped_lock lock{sendBudget->mutex};
    if (bytes > options.maxBufferedWebSocketBytes ||
        sendBudget->bytes > options.maxBufferedWebSocketBytes - bytes ||
        sendBudget->messages >= options.maxPendingWebSocketMessages) {
      throw std::length_error("WebSocket send admission limit exceeded");
    }
    auto reservation = std::make_shared<SendReservation>(sendBudget, bytes);
    sendBudget->bytes += bytes;
    ++sendBudget->messages;
    return reservation;
  }

  void SendText(WebSocketId id, std::string message) {
    auto it = websocketSessions.find(id);
    if (it == websocketSessions.end() || !it->second.socket->IsOpen()) {
      return;
    }
    auto& session = it->second;
    if (message.size() > options.maxBufferedWebSocketBytes ||
        session.bufferedBytes >
            options.maxBufferedWebSocketBytes - message.size() ||
        session.pendingMessages >= options.maxPendingWebSocketMessages) {
      std::cerr << "WebSocket send buffer limit exceeded\n";
      session.socket->Close(1013, "send buffer limit exceeded");
      return;
    }
    auto payload = std::make_shared<std::string>(std::move(message));
    session.bufferedBytes += payload->size();
    ++session.pendingMessages;
    std::array<wpi::net::uv::Buffer, 1> buffers{wpi::net::uv::Buffer{*payload}};
    std::weak_ptr<Impl> weak = weak_from_this();
    it->second.socket->SendText(
        buffers, [weak, id, payload](std::span<wpi::net::uv::Buffer>,
                                     wpi::net::uv::Error error) {
          if (auto owner = weak.lock()) {
            auto session = owner->websocketSessions.find(id);
            if (session != owner->websocketSessions.end()) {
              session->second.bufferedBytes -= payload->size();
              --session->second.pendingMessages;
              if (error) {
                std::cerr << "WebSocket send failed: " << error.str() << '\n';
                session->second.socket->Terminate(1011, "send failed");
              }
            }
          }
        });
  }

  void BroadcastText(std::string_view path, std::string message) {
    std::vector<WebSocketId> ids;
    for (const auto& [id, session] : websocketSessions) {
      if (session.path == path) {
        ids.push_back(id);
      }
    }
    for (auto id : ids) {
      SendText(id, message);
    }
  }

  ServerOptions options;
  std::unique_ptr<wpi::net::EventLoopRunner> ownedRunner;
  wpi::net::EventLoopRunner* runner;
  std::unique_ptr<LoopExecutor> ownedExecutor;
  LoopExecutor* executor;
  std::shared_ptr<wpi::net::uv::Tcp> listener;
  std::vector<std::weak_ptr<ClientConnection>> connections;
  std::vector<Route> routes;
  HttpHandler notFoundHandler;
  std::optional<std::filesystem::path> staticRoot;
  std::unique_ptr<choreo::async::WorkerPool> workers;
  std::unique_ptr<choreo::async::AsyncTaskScope> requestScope;
  std::vector<WebSocketRoute> websocketRoutes;
  std::map<WebSocketId, WebSocketSession> websocketSessions;
  std::string expectedHost;
  std::mutex registrationMutex;
  std::mutex lifecycleMutex;
  std::atomic<bool> running{false};
  std::atomic<std::uint16_t> port{0};
  std::atomic<WebSocketId> nextWebSocketId{1};
  std::shared_ptr<SendBudget> sendBudget = std::make_shared<SendBudget>();

  struct ClientConnection final
      : wpi::net::HttpServerConnection,
        std::enable_shared_from_this<ClientConnection> {
    ClientConnection(std::shared_ptr<wpi::net::uv::Stream> stream,
                     std::weak_ptr<Impl> owner, std::size_t maxBodyBytes,
                     std::size_t maxPendingRequests)
        : HttpServerConnection{stream, wpi::net::uv::Timer::Time{10}},
          impl{std::move(owner)},
          bodyLimit{maxBodyBytes},
          pendingLimit{maxPendingRequests} {
      m_request.messageBegin.connect([this] {
        requestHeaders.clear();
        requestBody.clear();
        bodyTooLarge = false;
      });
      m_request.header.connect([this](std::string_view name,
                                      std::string_view value) {
        auto key = Lower(name);
        auto [it, inserted] = requestHeaders.try_emplace(std::move(key), value);
        if (!inserted) {
          it->second += ", ";
          it->second += value;
        }
      });
      m_request.body.connect([this](std::string_view chunk) {
        if (requestBody.size() > bodyLimit ||
            chunk.size() > bodyLimit - requestBody.size()) {
          bodyTooLarge = true;
          return;
        }
        requestBody.append(chunk);
      });
      m_request.headersComplete.connect(
          [this](bool) { HandleUpgradeHeaders(); });
      m_dataConn.disconnect();
      m_dataConn = stream->data.connect_connection(
          [this](wpi::net::uv::Buffer& buffer, std::size_t size) {
            HandleData({buffer.base, size});
          });
    }

    void Close() { m_stream.Close(); }

   protected:
    void ProcessRequest() override {
      if (upgrading || ignoringRequests) {
        return;
      }
      try {
        auto owner = impl.lock();
        if (!owner || !owner->requestScope) {
          Close();
          return;
        }
        const auto header = [this](std::string_view name) {
          auto it = requestHeaders.find(name);
          return it == requestHeaders.end() ? std::string{} : it->second;
        };
        Reply reply{nextReply++,  m_request.GetMajor(), m_request.GetMinor(),
                    m_keepAlive,  header("origin"),     header("host"),
                    std::nullopt, std::nullopt};
        if (replies.size() >= pendingLimit) {
          reply.keepAlive = false;
          reply.response =
              ErrorResponse(503, "SERVER_BUSY", "Too many pending requests");
          bufferedResponseBytes += reply.response->body.size();
          replies.push_back(std::move(reply));
          ignoringRequests = true;
          m_stream.StopRead();
          SendNext();
          return;
        }
        if (!reply.keepAlive) {
          ignoringRequests = true;
          m_stream.StopRead();
        }
        if (bodyTooLarge) {
          reply.response =
              ErrorResponse(413, "PAYLOAD_TOO_LARGE",
                            "Request body exceeds the configured limit");
          bufferedResponseBytes += reply.response->body.size();
          replies.push_back(std::move(reply));
          SendNext();
          return;
        }
        HttpRequest request;
        request.method = llhttp_method_name(m_request.GetMethod());
        request.target = m_request.GetUrl();
        auto queryPosition = request.target.find('?');
        if (queryPosition == std::string::npos) {
          request.path = request.target;
        } else {
          request.path = request.target.substr(0, queryPosition);
          request.query = request.target.substr(queryPosition + 1);
        }
        request.body = requestBody;
        request.headers = requestHeaders;
        reply.request = std::move(request);
        replies.push_back(std::move(reply));
        SendNext();
      } catch (const std::exception& error) {
        std::cerr << "HTTP request admission failed: " << error.what() << '\n';
        Close();
      } catch (...) {
        std::cerr << "HTTP request admission failed\n";
        Close();
      }
    }

   private:
    struct Reply {
      std::uint64_t id;
      unsigned int major;
      unsigned int minor;
      bool keepAlive;
      std::string origin;
      std::string host;
      std::optional<HttpResponse> response;
      std::optional<HttpRequest> request;
    };

    static coro::task<void> Respond(std::shared_ptr<Impl> owner,
                                    std::weak_ptr<ClientConnection> connection,
                                    std::uint64_t id, HttpRequest request,
                                    std::stop_token stop) {
      try {
        auto response = co_await owner->Dispatch(std::move(request), stop);
        if (auto client = connection.lock()) {
          client->Complete(id, std::move(response));
        }
      } catch (const std::exception& error) {
        std::cerr << "HTTP response failed: " << error.what() << '\n';
        if (auto client = connection.lock()) {
          client->Close();
        }
      } catch (...) {
        std::cerr << "HTTP response failed\n";
        if (auto client = connection.lock()) {
          client->Close();
        }
      }
    }

    void HandleData(std::string_view data) {
      if (ignoringRequests) {
        return;
      }
      try {
        auto remaining = m_request.Execute(data);
        if (upgrading) {
          if (remaining.size() > kMaxUpgradeBytes - upgradeBytes.size()) {
            Close();
            return;
          }
          upgradeBytes.append(remaining);
          TryUpgrade();
        } else if (m_request.HasError()) {
          Close();
        }
      } catch (const std::exception& error) {
        std::cerr << "HTTP input failed: " << error.what() << '\n';
        Close();
      } catch (...) {
        std::cerr << "HTTP input failed\n";
        Close();
      }
    }

    void HandleUpgradeHeaders() {
      if (!m_request.IsUpgrade() || ignoringRequests) {
        return;
      }
      auto owner = impl.lock();
      if (!owner) {
        Close();
        return;
      }
      websocketPath = std::string{PathOnly(m_request.GetUrl())};
      websocketTarget = std::string{m_request.GetUrl()};
      auto route = owner->FindWebSocketRoute(websocketPath);
      auto origin = requestHeaders.find("origin");
      auto host = requestHeaders.find("host");
      auto originValue = origin == requestHeaders.end()
                             ? std::string_view{}
                             : std::string_view{origin->second};
      auto hostValue = host == requestHeaders.end()
                           ? std::string_view{}
                           : std::string_view{host->second};
      auto upgrade = requestHeaders.find("upgrade");
      auto key = requestHeaders.find("sec-websocket-key");
      auto version = requestHeaders.find("sec-websocket-version");
      if (upgrade == requestHeaders.end() ||
          Lower(upgrade->second) != "websocket" ||
          key == requestHeaders.end() || version == requestHeaders.end() ||
          !route || !owner->IsHostAllowed(hostValue) ||
          !owner->IsOriginAllowed(originValue, hostValue)) {
        ignoringRequests = true;
        Close();
        return;
      }
      websocketKey = key->second;
      websocketVersion = version->second;
      websocketCallbacks = route->callbacks;
      upgrading = true;
      CancelRequestTimeout();
      m_stream.StopRead();
    }

    void TryUpgrade() {
      if (!upgrading || writing || !replies.empty() || m_stream.IsClosing()) {
        return;
      }
      auto owner = impl.lock();
      if (!owner) {
        Close();
        return;
      }
      m_dataConn.disconnect();
      m_endConn.disconnect();
      m_messageCompleteConn.disconnect();
      auto self = shared_from_this();
      auto socket = wpi::net::WebSocket::CreateServer(m_stream, websocketKey,
                                                      websocketVersion);
      socket->SetMaxMessageSize(owner->options.maxWebSocketMessageBytes);
      m_stream.StopRead();
      socket->SetData(std::move(self));
      auto id = owner->AddWebSocket(websocketPath, socket, websocketCallbacks);
      auto callbacks = websocketCallbacks;
      std::weak_ptr<Impl> weakOwner = owner;
      auto weakClient = weak_from_this();
      auto target = websocketTarget;
      socket->open.connect(
          [callbacks, id, target, weakClient](std::string_view) {
            if (callbacks.onOpen) {
              try {
                callbacks.onOpen(id, target);
              } catch (...) {
                std::cerr << "WebSocket open handler failed\n";
              }
            }
            if (auto client = weakClient.lock()) {
              if (!client->m_stream.IsClosing()) {
                if (!client->upgradeBytes.empty()) {
                  wpi::net::uv::Buffer bytes{client->upgradeBytes};
                  client->m_stream.data(bytes, client->upgradeBytes.size());
                  client->upgradeBytes.clear();
                }
                client->m_stream.StartRead();
              }
            }
          });
      socket->text.connect([callbacks, id](std::string_view text, bool final) {
        if (final && callbacks.onText) {
          try {
            callbacks.onText(id, text);
          } catch (...) {
            std::cerr << "WebSocket text handler failed\n";
          }
        }
      });
      socket->closed.connect([weakOwner, callbacks, id](
                                 std::uint16_t code, std::string_view reason) {
        if (auto owner = weakOwner.lock()) {
          owner->RemoveWebSocket(id);
        }
        if (callbacks.onClose) {
          try {
            callbacks.onClose(id, code, reason);
          } catch (...) {
            std::cerr << "WebSocket close handler failed\n";
          }
        }
      });
    }

    void Complete(std::uint64_t id, HttpResponse response) {
      if (m_stream.IsClosing()) {
        return;
      }
      auto it =
          std::find_if(replies.begin(), replies.end(),
                       [id](const Reply& reply) { return reply.id == id; });
      if (it == replies.end()) {
        return;
      }
      auto owner = impl.lock();
      if (!owner) {
        Close();
        return;
      }
      if (response.status < 100 || response.status > 599 ||
          HasHeaderInjection(response.contentType) ||
          std::any_of(response.headers.begin(), response.headers.end(),
                      [](const auto& header) {
                        auto name = Lower(header.first);
                        return !IsToken(header.first) ||
                               HasHeaderInjection(header.second) ||
                               name == "content-length" || name == "connection";
                      })) {
        response = ErrorResponse(500, "INVALID_RESPONSE",
                                 "Handler returned an invalid response");
      }
      const auto limit = owner->options.maxBufferedResponseBytes;
      if (response.body.size() > limit ||
          bufferedResponseBytes > limit - response.body.size()) {
        response =
            ErrorResponse(503, "SERVER_BUSY", "Response buffer limit exceeded");
      }
      bufferedResponseBytes += response.body.size();
      it->response = std::move(response);
      SendNext();
    }

    void SendNext() {
      if (writing || m_stream.IsClosing()) {
        return;
      }
      if (replies.empty()) {
        TryUpgrade();
        return;
      }
      auto& reply = replies.front();
      if (!reply.response) {
        if (reply.request) {
          auto owner = impl.lock();
          if (!owner || !owner->requestScope) {
            Close();
            return;
          }
          auto request = std::move(*reply.request);
          reply.request.reset();
          try {
            owner->requestScope->Start(
                Respond(owner, weak_from_this(), reply.id, std::move(request),
                        owner->requestScope->StopToken()));
          } catch (const std::exception& error) {
            std::cerr << "HTTP request admission failed: " << error.what()
                      << '\n';
            Close();
          }
        }
        return;
      }
      const auto& response = *reply.response;
      auto output = std::make_shared<std::string>();
      wpi::util::raw_string_ostream os{*output};
      wpi::util::print(os, "HTTP/{}.{} {} {}\r\n", reply.major, reply.minor,
                       response.status, ReasonPhrase(response.status));
      if (!reply.keepAlive) {
        os << "Connection: close\r\n";
      }
      BuildCommonHeaders(os);
      os << "Content-Type: " << response.contentType << "\r\n";
      wpi::util::print(os, "Content-Length: {}\r\n", response.body.size());
      if (auto owner = impl.lock();
          owner && !reply.origin.empty() &&
          owner->IsOriginAllowed(reply.origin, reply.host)) {
        os << "Access-Control-Allow-Origin: " << reply.origin
           << "\r\nVary: Origin\r\n";
      }
      for (const auto& [name, value] : response.headers) {
        os << name << ": " << value << "\r\n";
      }
      os << "\r\n" << response.body;
      os.flush();
      writing = true;
      wpi::net::uv::Buffer buffer{*output};
      m_stream.Write(
          {&buffer, 1}, [weak = weak_from_this(), output](auto, auto error) {
            if (auto self = weak.lock()) {
              self->writing = false;
              if (error || self->replies.empty()) {
                self->Close();
                return;
              }
              auto& sent = self->replies.front();
              auto keepAlive = sent.keepAlive;
              self->bufferedResponseBytes -= sent.response->body.size();
              self->replies.pop_front();
              if (!keepAlive) {
                self->Close();
              } else {
                self->SendNext();
              }
            }
          });
    }

    std::weak_ptr<Impl> impl;
    std::size_t bodyLimit;
    std::size_t pendingLimit;
    static constexpr std::size_t kMaxUpgradeBytes = 1024 * 1024;
    std::deque<Reply> replies;
    std::uint64_t nextReply = 0;
    std::size_t bufferedResponseBytes = 0;
    std::map<std::string, std::string, std::less<>> requestHeaders;
    std::string requestBody;
    std::string websocketPath;
    std::string websocketTarget;
    std::string websocketKey;
    std::string websocketVersion;
    std::string upgradeBytes;
    WebSocketCallbacks websocketCallbacks;
    bool bodyTooLarge = false;
    bool ignoringRequests = false;
    bool upgrading = false;
    bool writing = false;
  };
};

ApiServer::ApiServer(ServerOptions options)
    : m_impl{std::make_shared<Impl>(std::move(options))} {}

ApiServer::ApiServer(wpi::net::EventLoopRunner& eventLoop,
                     ServerOptions options)
    : m_impl{std::make_shared<Impl>(eventLoop, std::move(options))} {}

ApiServer::ApiServer(wpi::net::EventLoopRunner& eventLoop,
                     LoopExecutor& executor, ServerOptions options)
    : m_impl{std::make_shared<Impl>(eventLoop, executor, std::move(options))} {}

ApiServer::~ApiServer() {
  if (m_impl) {
    m_impl->Stop();
  }
}

void ApiServer::RegisterRoute(std::string method, std::string pathTemplate,
                              HttpHandler handler) {
  m_impl->RegisterRoute(std::move(method), std::move(pathTemplate),
                        std::move(handler));
}

void ApiServer::RegisterNotFoundHandler(HttpHandler handler) {
  m_impl->RegisterNotFoundHandler(std::move(handler));
}

void ApiServer::RegisterStaticDirectory(std::filesystem::path root) {
  m_impl->RegisterStaticDirectory(std::move(root));
}

void ApiServer::RegisterWebSocketRoute(std::string path,
                                       WebSocketCallbacks callbacks) {
  m_impl->RegisterWebSocketRoute(std::move(path), std::move(callbacks));
}

void ApiServer::Start() {
  m_impl->Start();
}

void ApiServer::Stop() {
  m_impl->Stop();
}

bool ApiServer::IsRunning() const noexcept {
  return m_impl->running;
}

std::uint16_t ApiServer::Port() const noexcept {
  return m_impl->port;
}

void ApiServer::SendText(WebSocketId connection, std::string message) {
  std::weak_ptr<Impl> weakImpl = m_impl;
  auto reservation = m_impl->ReserveSend(message.size());
  m_impl->executor->Post([weakImpl, connection, message = std::move(message),
                          reservation = std::move(reservation)]() mutable {
    reservation.reset();
    if (auto impl = weakImpl.lock()) {
      impl->SendText(connection, std::move(message));
    }
  });
}

void ApiServer::BroadcastText(std::string_view path, std::string message) {
  std::weak_ptr<Impl> weakImpl = m_impl;
  std::string route{path};
  if (route.size() > m_impl->options.maxBufferedWebSocketBytes ||
      message.size() >
          m_impl->options.maxBufferedWebSocketBytes - route.size()) {
    throw std::length_error("WebSocket send admission limit exceeded");
  }
  auto reservation = m_impl->ReserveSend(route.size() + message.size());
  m_impl->executor->Post([weakImpl, route = std::move(route),
                          message = std::move(message),
                          reservation = std::move(reservation)]() mutable {
    reservation.reset();
    if (auto impl = weakImpl.lock()) {
      impl->BroadcastText(route, std::move(message));
    }
  });
}

}  // namespace choreo::api
