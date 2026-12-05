# Expression WebSocket host

This loopback-only host forwards WebSocket text frames to a separate
`wpilib_expression_server` stdio process per connection. It does not depend on
the Choreo application or its API. Install/build the native service first, then:

```powershell
pnpm --filter @choreo/expression-service-websocket exec node src\cli.mjs `
  --server C:\path\to\wpilib_expression_server.exe `
  --origin http://localhost:3000
```

The host prints a JSON `ready` record containing its WebSocket URL. The port
defaults to an available port; `--port` selects a port and `--origin` may be
specified multiple times. Browser origins must match explicitly; the listener
binds only `127.0.0.1`. Origin checks protect against unapproved browser pages,
not other local processes that can forge an Origin header. Do not expose this
host to a network without adding authentication and access controls.

The exported `startExpressionWebSocketServer` function supports embedding; call
its asynchronous `close()` to terminate connections and child processes.
`EXPRESSION_SERVICE_BIN` can be set to the native executable to run the
standalone browser integration test.
