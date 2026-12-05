# WPILib expression service

This package combines the independent expression completion engine and LSP
session with `wpilib-expression` evaluation, units, and geometry. It has no
dependency on Choreo documents, projects, endpoints, or UI state.

With the expression completion, LSP, WPILib expression, and WPILib dependencies
installed in a CMake prefix, configure this package independently:

```powershell
cmake -S .\wpilib-expression-service -B .\wpilib-expression-service\build `
  -DCMAKE_PREFIX_PATH=C:\path\to\dependencies
cmake --build .\wpilib-expression-service\build
ctest --test-dir .\wpilib-expression-service\build --output-on-failure
cmake --install .\wpilib-expression-service\build --prefix C:\path\to\install
```

Consumers use `find_package(wpilib-expression-service CONFIG REQUIRED)` and
link `wpilib::expression_service`. The dependencies must also be discoverable
through `CMAKE_PREFIX_PATH`.

The installable `wpilib::expression_service` CMake target provides
`wpilib-expression-service/service.hpp`. `ExpressionService` owns one protocol
session and an `EvaluationContext`. `Receive` accepts one JSON-RPC message and
sends zero or more JSON responses through the supplied callback; the host owns
transport, authentication, synchronization, and connection lifetime. Create a
separate service per connection. `MakeCompletionCatalog` also allows hosts to
use the LSP library directly with their own declared variables. Declarations
need only names, types, and dimensions, not evaluable initializers.

The `wpilib_expression_server` executable hosts one service over standard LSP
stdio framing (`Content-Length` in bytes, CRLF-separated headers). It writes
protocol messages only to stdout and errors to stderr. Its input limit is 1 MiB
per message. The optional [`expression-service-websocket`](../expression-service-websocket)
package provides a loopback WebSocket host for browsers. Alternatively a host can
forward one JSON-RPC message per text frame directly to an `ExpressionService`,
with suitable origin/authentication policy. Choreo hosts its own
project-specific protocol subset.

In addition to the LSP operations documented in
[`expression-lsp`](../expression-lsp), the service accepts these JSON-RPC
requests after initialization:

- `expression/setVariables`: `{ "variables": [{ "id": "distance", "name":
  "distance", "expression": "2 m", "namespacePath": "" }] }`. Replaces the
  evaluation context atomically and updates completion declarations from the
  evaluated variables. An invalid replacement returns an error and keeps the
  previous state.
- `expression/setDeclarations`: `{ "variables": { "robot": { "type": "Pose" },
  "length": { "type": "Quantity", "dimension": { "meter": 1 } } } }`.
  Replaces completion declarations only, without evaluating initializers or
  changing the evaluation context. The caller must keep both contexts current.
  Built-in constants such as `pi` cannot be shadowed. Dimension names must be
  supported base units, including when their exponent is zero.
- `expression/analyze`: `{ "expression": "distance + 1 m" }`. Returns
  `{ status, dependencies, preview?, diagnostic? }`; previews include `type`,
  JSON `value`, and, for quantities, a base `dimension`. Scalar values use SI
  units. Geometry values are structured JSON; diagnostics identify incomplete,
  syntax, or evaluation errors.
- `expression/analyzeGeometryHandles`: `{ "expression": "Ellipse(Pose(1 m,
  width, 30 deg), 2 m, 1 m)" }`. Returns an opaque `handleId`, the geometry
  `type`, `representation` (`standard`, `rectangle-corners`, `circle`,
  `regular-polygon-inscribed-circle`, or `regular-polygon-circumscribed-circle`), and
  a `components` array of `{ id, value, editable, reason }` in SI units, plus
  `canInsertVertex` for inline translation-array polygons. Representation
  describes the constructor independently of component editability.
  Regular polygons retain type `Polygon`, have `center.x`, `center.y`,
  `center.heading`, `radius`, and dimensionless `vertexCount` components,
  and cannot insert/remove individual vertices. Counts are integers from 3 to
  4096 and radii must be positive.
  Simple variable-plus-or-minus-literal offsets are editable; other
  variable-dependent and unsupported components are read-only.
  Handles belong to the current connection and evaluation context; changing
  the context invalidates them. Up to 256 recent handles are retained. The host
  must also verify that its document expression has not changed before applying
  the returned expression, and discard handles after reconnecting.
- `expression/editGeometryHandle`: `{ "handleId": "...", "edits": [{ "id":
  "size.x", "value": 3 }] }`. Rewrites only the requested editable components
  and returns `{ "expression": "..." }`. Handles use the connection-local,
  context-bound cache and host-side stale-document requirements described above.
  The TypeScript client exposes `analyzeGeometryHandles` and
  `editGeometryHandle`.
- `expression/insertPolygonVertex`: `{ "handleId": "...", "edgeIndex": 0 }`.
  Inserts the evaluated edge midpoint as an editable literal and returns the
  rewritten expression. The final zero-based index selects the closing edge.
  It uses the same handle and freshness rules as geometry component edits. The
  TypeScript client exposes `insertPolygonVertex`.
- `expression/removePolygonVertex`: `{ "handleId": "...", "vertexIndex": 0 }`.
  Removes the selected inline vertex and returns the rewritten expression;
  at least three vertices must remain. It uses the same handle and freshness
  rules as other geometry edits. The client exposes `removePolygonVertex`.

Setups are connection-local. Updating declarations does not automatically
publish new diagnostics for open documents; edit or reconfigure the document
to request them again. LSP completion and signatures do not evaluate variable
initializers. Runtime analysis uses the last successfully configured evaluation
context.
