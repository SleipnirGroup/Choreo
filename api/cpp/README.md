# Choreo API Server

`choreo::api::ApiServer` hosts the HTTP listener, HTTP/WebSocket connections,
route dispatch, and shutdown. It can own a private `wpinet` event loop or use a
caller-owned `wpi::net::EventLoopRunner`. It does not contain project or
trajectory business logic; callers register handlers before starting the
server.

The server can instead use a caller-owned `wpi::net::EventLoopRunner`. In that
mode the caller owns the loop lifetime and must keep it running until after the
server is stopped and destroyed. This lets a higher-level application runtime
share one loop with its own serialized services without making those services
depend on the HTTP server.

```cpp
choreo::api::ApiServer api;
api.RegisterRoute("GET", "/api/v1/snapshot", [](const auto& request) {
  return choreo::api::HttpResponse{200, "application/json", "{}", {}};
});
api.RegisterWebSocketRoute(
    "/api/v1/events",
    choreo::api::WebSocketCallbacks{
      .onOpen = [](choreo::api::WebSocketId id, std::string_view target) {},
        .onText = [](choreo::api::WebSocketId id, std::string_view message) {},
        .onClose = [](choreo::api::WebSocketId id, std::uint16_t code,
                      std::string_view reason) {}});
api.Start();
const auto port = api.Port();
```

HTTP route templates use `{name}` path parameters. Request header names are normalized to lower case. HTTP and WebSocket callbacks execute on the server event-loop thread, so they should be short and non-blocking; `SendText` and `BroadcastText` may be called from other threads. Register all routes before `Start()`. The default bind address is loopback and port `0` requests an available ephemeral port. The bind address must be a numeric IPv4 loopback address, and HTTP requests and WebSocket upgrades must send a `Host` header exactly matching the bound address and selected port. A supplied `Origin` must be same-origin or listed in `ServerOptions::allowedOrigins`; this is checked before dispatch for all HTTP requests and WebSocket upgrades. Requests without an `Origin` header are accepted for non-browser clients. Allowed cross-origin HTTP responses include the matching `Access-Control-Allow-Origin` header.

Handlers should acknowledge long-running operations promptly; the owning
service runs the work and reports its outcome separately. Requests on the
same connection are dispatched serially, and pending requests and buffered
response bodies are limited by `ServerOptions`. Static-file reads run on a
bounded worker pool. WebSocket message size and per-connection incoming and
outgoing buffering are also limited by `ServerOptions`.
`SendText` and `BroadcastText` throw `std::length_error` if their pending
cross-thread send admission limit is exceeded.
Call `Start()` and `Stop()` off the server event loop; calls on that loop are
rejected to avoid deadlock.

The loopback integration test is `choreo_api_server.loopback`.

Standalone builds use the pinned source-built WPILib dependency for networking
and the center-frame field convention:

```powershell
cmake -S api\cpp -B build\api
cmake --build build\api --config Release --parallel 3
ctest --test-dir build\api -C Release --output-on-failure
```

Session snapshots carry the separate variables document's source text.
Projects and trajectories use the v4 schemas on main, not embedded structured
variables or event command trees.

`RegisterStaticDirectory` installs one not-found handler for a canonical
directory. It serves only GET requests, rejects traversal and malformed
percent-encoding, refuses symlinks that resolve outside the root, and serves
`index.html` for extensionless UI routes. `/api/` remains reserved for API
routes; an unknown API path is still a 404. Static files are limited to 64 MiB
and read on the server's bounded worker pool.
