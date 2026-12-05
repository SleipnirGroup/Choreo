# Expression UI

`@choreo/expression-ui` provides a React expression input independent of the
host application's data model and transport. Supply a stable
`AssistanceProvider` for the current editor context. Replace it when that
context changes; the editor aborts pending requests and calls `close` on the old
provider. Providers must honor the abort signal when possible and release their
document resources in `close`. Completion cursor and edit offsets use UTF-16
code units. Analysis returns presentation-ready preview and diagnostic strings.
Completion edits may include numbered `edit.tabstops`, whose ranges are
relative to the inserted text. The input selects the first stop and supports
Tab/Shift+Tab navigation; editing a stop adjusts later ranges, and Tab after
the final stop moves to the snippet's final cursor. Escape, blur, or editing
outside the active stop ends the snippet session.

The host supplies the input's value and commit handler, its label and input
styling, and any evaluation or language-server integration. Popup colors can be
customized on the document body with the `--expression-popup-*`,
`--expression-detail-color`, and `--expression-selection-background` CSS
properties; the popup is rendered in a portal.

The package exports TypeScript source and CSS modules. Consumers need a
React-compatible bundler that handles both, and must provide React and ReactDOM.
The optional `@choreo/expression-ui-lsp` package supplies a provider for the
expression service's WebSocket protocol without depending on an application
schema.

Quantity dimensions use the shared `ScalarDimension` type, exported by
`@choreo/expression-lsp` and `@choreo/expression-types`. It maps the supported
base-unit names (`meter`, `kilogram`, `second`, `ampere`, `kelvin`, `mole`,
`candela`, `currency`, `count`, and `radian`) to numeric exponents. Omitted
names mean zero, so `{}` is dimensionless. The expression client rejects
unknown base-unit names and non-integer exponents in analysis responses.

## Geometry handles and demo

`GeometryHandles` renders WPILib geometry analysis inside a host-owned SVG
coordinate frame. Pass the analysis returned by
`ExpressionLanguageClient.analyzeGeometryHandles`, a ref to the transformed
SVG group, and an `onCommit` handler. The handler receives component edits in
SI units on pointer release or a keyboard adjustment; provide `onError` to
report rejected commits.
Use `editGeometryHandle` to rewrite the expression;
before applying its result, verify that the source and evaluation context are
still the ones analyzed. Disable editing while a commit is pending. The
component previews locally and does not mutate referenced variables.
The overlay delegates rendering to type- and style-specific components while
sharing pointer handling and the public `GeometryHandles` interface.
Geometry analysis identifies the evaluated type and its representation:
`rectangle-corners` for two-corner rectangles, `circle` for the translation
and radius ellipse constructor, `regular-polygon-inscribed-circle` and
`regular-polygon-circumscribed-circle` for circle-based regular polygons, and
`standard` otherwise. Representation is
independent of whether components are editable. Component IDs use `x`, `y`,
and `heading` for poses, `center.*` and `size.*` for shapes, `corner.N.*` for
rectangle corners, and `vertex.N.*` for polygon vertices; circles use `radius`.
Polygon components are ordered as `vertex.0.x`, `vertex.0.y`, and so on.
Positions, sizes, and radii are meters, and headings are radians. The service
validates edits against the analyzed components and the client rejects missing
or unknown geometry types and representations.
Simple variable-plus-or-minus-literal offsets are draggable: edits adjust the
literal without replacing the variable.
Handle arrows show the editable directions, including partially locked
positions and rotated size axes. Cursors indicate horizontal or vertical
screen-aligned movement; other editable handles use a grab cursor. Rotation
handles use a curved arrow; locked handles show a lock.
Editable handles are keyboard-focusable and show a focus ring; locked handles
are skipped. Arrow keys move positions in the geometry frame (right/left change
x, up/down change y), respecting locked axes. For size and radius handles,
right/up increase and left/down decrease along the shape's local axis; rotation
uses the same keys for positive/negative rotation. Each key press commits using
the same snapshot and freshness checks as a drag. The step is 0.1 m of handle
movement or 5 degrees of rotation; rectangle size changes by twice the handle
movement. Shift multiplies the step by 10, Alt divides it by 10, and both
modifiers may be combined. All handle previews and commits round changed
components to 0.0001 meters or radians; sub-resolution moves that leave all
components unchanged do not commit. Typed expressions retain their precision.
Further edits wait until the current commit finishes.
Disabling editing cancels an active drag and discards its preview.
Translation and transform guides connect the origin to the position handle;
rotation and transform guides show the heading and a dashed positive-x
reference, with a translucent sector showing the shortest signed angular sweep.
For inline translation-array polygons, provide `onInsertVertex` to show a plus
handle at each edge midpoint (including the closing edge). The callback receives
the analyzed geometry and zero-based edge index; call
`ExpressionLanguageClient.insertPolygonVertex` and perform the same
source/context freshness checks as for component edits. New vertices contain
the evaluated midpoint as editable meter literals; existing vertex expressions
are preserved.
Provide `onRemoveVertex` to show minus handles when the polygon has more than
three vertices. Use `removePolygonVertex` with the zero-based vertex index and
the same freshness checks. Removing a vertex may remove its variable
references, but does not change the remaining expressions.
Polygon center and rotation handles transform the whole polygon around the
arithmetic mean of its vertices. Translation along an axis is available only
when every vertex is editable on that axis; rotation requires both axes of
every vertex to be editable.

Circle-based regular polygons remain `Polygon`, but show center, heading,
and radius handles plus a dashed defining circle. These controls preserve
regularity rather than moving individual vertices. Their analysis includes
dimensionless `vertexCount`.

To try the standalone demo, first build `wpilib_expression_server` as described
in the [service README](../wpilib-expression-service/README.md). From the
repository root, start the demo and follow the printed URL:

```text
pnpm demo:geometry
```

The launcher searches common build locations. If the executable is elsewhere,
pass its actual path using `pnpm demo:geometry --server "<executable>"` or set
`EXPRESSION_SERVICE_BIN`. It verifies that the server starts, then launches
both the page and its connection-local WebSocket host. If port 4179 is in use,
the launcher chooses another port. Stop both servers with Ctrl+C.

The page uses a separate
connection-local context with `width = 2 m`; change the expression or select
an example to try locked components. Its WebSocket URL can be changed on the
page. No Choreo project or application server is required.
