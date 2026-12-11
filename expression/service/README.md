# Expression service

This package exposes `choreo-expression-evaluation` evaluation, units,
geometry, and editing metadata over JSON-RPC. It has no dependency on Choreo
documents, projects, endpoints, or UI state.

With the expression evaluation and WPILib dependencies
installed in a CMake prefix, configure this package independently:

```powershell
cmake -S .\expression\service -B .\expression\service\build `
  -DCMAKE_PREFIX_PATH=C:\path\to\dependencies
cmake --build .\expression\service\build
ctest --test-dir .\expression\service\build --output-on-failure
cmake --install .\expression\service\build --prefix C:\path\to\install
```

Consumers use `find_package(choreo-expression-service CONFIG REQUIRED)` and
link `choreo::expression_service`. The dependencies must also be discoverable
through `CMAKE_PREFIX_PATH`.

The installable `choreo::expression_service` CMake target provides
`choreo/expression/service/service.hpp`. `ExpressionService` owns one protocol
session and an `EvaluationContext`. `Receive` accepts one JSON-RPC message and
sends zero or more JSON responses through the supplied callback; the host owns
transport, authentication, synchronization, and connection lifetime. Create a
separate service per connection. `MakeCompletionCatalog` builds metadata for
local editor assistance. Declarations need only names, types, and dimensions,
not evaluable initializers.

The `choreo_expression_server` executable hosts one service over standard LSP
stdio framing (`Content-Length` in bytes, CRLF-separated headers). It writes
protocol messages only to stdout and errors to stderr. Its input limit is 1 MiB
per message. A host can alternatively forward one JSON-RPC message per text
frame directly to an `ExpressionService`,
with suitable origin/authentication policy. Choreo hosts its own
project-specific protocol subset.

After an `initialize` request, the service accepts these JSON-RPC requests:

- `expression/setVariableDocument`: `{ "source": "width: Length = 2 m;" }`.
  Parses and evaluates a declaration document and replaces the context only
  when the entire document is valid, retaining directly assigned context
  values. An invalid document returns diagnostics without changing the last
  published context. Returns `{ "diagnostics": [{ "message",
  "start", "end" }] }`; offsets are UTF-8 bytes and the end is exclusive.
  The caller must serialize updates and associate results with the submitted
  source. A valid publication invalidates geometry handles; an invalid draft
  does not. The
  TypeScript client's `setVariableDocument` serializes context updates,
  converts diagnostic positions to UTF-16, and restores the last published
  document on reconnect.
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
- `expression/catalog`: `{}`. Returns `variables`, `units`, and `types`
  keyed by name, each with a canonical `name` and optional base `dimension`,
  plus function overloads with `name`, `returnType`, `parameterTypes`,
  `parameterNames`, `variadic`, and `isMethod`. It contains no variable
  initializers or evaluated values. Retrieve it again after changing variables
  or declarations; the TypeScript client caches and invalidates it per context
  and connection.
- `expression/analyze`: `{ "expression": "distance + 1 m" }`. Returns
  `{ status, dependencies, preview?, diagnostic? }`; previews include `type`,
  JSON `value`, and, for quantities, a base `dimension`. Scalar values use SI
  units. Geometry values are structured JSON; diagnostics identify incomplete,
  syntax, or evaluation errors. Located diagnostics provide `offset` and,
  when the source range is known, `endOffset` (exclusive), in UTF-8 bytes.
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
  A heading edit may specify `"format": "degrees"` to write its literal in
  degrees rounded to 0.001 degree; its `value` remains in radians. For variable
  offsets, the rewritten offset literal is rounded.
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

Setups are connection-local. Completion and signatures are computed locally
from the catalog without evaluating variable initializers. Runtime analysis
uses the last successfully configured evaluation context.
