# Expression UI

`@choreo/expression-ui` provides a single-line CodeMirror expression editor
independent of the host application's data model and transport. The editor
highlights expression tokens and displays unambiguous argument-name hints
when the provider supplies them, including when the editor is not focused.
Hints track edits while updated results are pending, and the local language
provider retains unambiguous hints for temporarily empty arguments and
unfinished member accesses. Supply a stable
`AssistanceProvider` for the current editor context. Replace it when that
context changes; the editor aborts pending requests and calls `close` on the old
provider. Providers must honor the abort signal when possible and release their
document resources in the optional `close` callback. Completion cursor and edit offsets use UTF-16
code units. Analysis returns presentation-ready preview and diagnostic strings
and may provide UTF-16 diagnostic positions or ranges for an inline underline.
Local argument mismatches and native validation errors use their source ranges;
errors without a known location remain in the message below the editor. Error
messages appear below the editor; signature help and
CodeMirror completion suggestions use separate caret-positioned tooltips.
Completion signatures appear directly in the suggestion list. While updated
suggestions are pending, the previous list remains visible but cannot be applied.
Analysis also runs without focus. Previous diagnostics remain visible while
analysis updates; diagnostic underlines follow edits until a new result replaces
them. Single-line editors have an underline, which turns red for invalid input.
Completion edits may include numbered `edit.tabstops`, whose ranges are
relative to the inserted text. The input selects the first stop and supports
Tab/Shift+Tab navigation; editing a stop adjusts later ranges, and Tab after
the final stop moves to the snippet's final cursor. Tab accepts an active
completion before advancing, preserving the current snippet when the
completion has no tab stops. Escape, blur, or editing
outside the active stop ends the snippet session.

The host supplies the input's value and commit handler, its label and input
styling, and any evaluation or language-server integration. `inputClassName`
is applied to the CodeMirror editable element rather than an HTML input.
Popup colors can be
customized on the editor's ancestors with the `--expression-popup-*`,
`--expression-detail-color`, and `--expression-selection-background` CSS
properties.
Token, hint, and diagnostic colors can be customized with `--expression-number-color`,
`--expression-string-color`, `--expression-function-color`,
`--expression-boolean-color`, `--expression-hint-color`,
`--expression-diagnostic-color`, and `--expression-invalid-color`.
The caret follows the editor text color by
default and can be overridden with `--expression-caret-color`.

The package exports TypeScript source and CSS modules. Consumers need a
React-compatible bundler that handles both, and must provide React and ReactDOM.
The optional `@choreo/expression-ui-lsp` package supplies a provider for the
expression service's WebSocket protocol without depending on an application
schema. It retrieves declaration metadata once per context and computes
completion, signature help, and parameter hints locally. Evaluation and
geometry editing remain in the native service.

## Variables document editor

`VariablesDocumentEditor` is a separate multiline source editor. It does not
parse, evaluate, or save the document. The host owns the source and must update
`value` from `onDraftChange`; external changes to `value` replace the editor
content, including while it is unfocused. External replacements reset undo
history, while normal edits support undo and redo.

```tsx
<VariablesDocumentEditor
  ariaLabel="Variables"
  value={source}
  onDraftChange={setSource}
  onApply={(draft) => saveVariables(draft)}
  diagnostics={{ source: analyzedSource, items: diagnostics }}
/>
```

`onApply` receives the exact current text, including empty or invalid drafts,
when Apply or Ctrl/Command+Enter is pressed. Enter inserts a newline when no
completion is selected. Tab accepts an active completion before advancing through
snippet arguments; otherwise it retains its normal focus-navigation behavior.
While a visible completion is updating, Tab cannot accept its stale suggestion.
The host handles persistence,
errors, asynchronous work, and any conflict policy. Diagnostics are supplied as
`{ message, from, to }` objects with half-open UTF-16 offsets; the `source`
must be the exact source that was analyzed. Stale diagnostics are hidden.
Zero-length and invalid ranges still show their messages but are not underlined.
`enabled={false}` makes the editor read-only and disables Apply, and
`inputClassName` styles the editable element. The component exports
`VariablesDocumentEditorProps` and `VariablesDocumentDiagnostic`.
The editor only renders supplied diagnostics; it does not schedule analysis or
resolve asynchronous revision or context races. An adapter should discard stale
responses, associate each result with its analyzed source, and map service
`start`/`end` offsets to `from`/`to`.

Pass a stable `completionProvider` to enable completion while typing or with
Ctrl+Space. It receives the complete source and UTF-16 caret position and
returns completion edits in document-relative UTF-16 offsets. Errors are
displayed by the editor; stale responses and edits are discarded. The optional
`@choreo/expression-ui-lsp` adapter exports
`createVariableDocumentCompletionProvider(client)`, which uses the service's
last published catalog and supplies declaration types, units, variables,
namespaces, functions, and constructor snippets. Earlier syntactically valid
draft declarations are also offered provisionally, even before publication.
Set `typeHintsEnabled` only while the current source is published to display
inferred type hints for declarations without annotations. Hints are cleared
while a draft is being evaluated or is invalid.
Typing a new declaration name offers a snippet with editable type and
initializer placeholders.
Replace the provider when the
published context changes. Until then, completion can reflect the previous
context while the document is updating.

Declarations use `name: Type = expression;`, for example
`speed: Quantity("m/s") = 3 m / s;`. References must point to earlier
declarations; use full paths from the document root for namespaced variables.
Built-in names are reserved for variables and namespaces at every level.
Completion excludes later declarations and self-references.

For live publication, the optional `useVariableDocument(provider, options)`
hook provides a reusable adapter. Its stable provider implements
`setVariableDocument(source, signal)` and returns diagnostics with UTF-16
`start`/`end` offsets. The provider must publish only a completely valid document;
diagnostics mean the previous context is unchanged. The hook parses each draft locally, debounces
publication, combines current syntax and service diagnostics, and ignores
aborted or stale results and errors. The provider must serialize
context-changing operations, including requests already sent when aborted;
`ExpressionLanguageClient` does this. The host owns the provider and its
connection lifetime.

```tsx
const document = useVariableDocument(client, {
  initialSource: "width: Length = 2 m;",
  debounceMs: 150
});
const publishedRevision = useRef(-1);
if (document.published) publishedRevision.current = document.revision;
const completionProvider = useMemo(
  () => createVariableDocumentCompletionProvider(client),
  [client, publishedRevision.current]
);
<VariablesDocumentEditor
  ariaLabel="Variables"
  value={document.source}
  onDraftChange={document.update}
  onApply={document.apply}
  diagnostics={document.diagnostics}
  completionProvider={completionProvider}
  typeHintsEnabled={document.published}
/>;
```

`initialSource` is read on mount; call `update(source)` for later replacements.
Changes to `debounceMs` apply to subsequent revisions.
`apply(source)` requests another publication even when unchanged. The hook
exposes `revision`, `updating`, `published`, `hasPublished`, and `error` so
hosts can warn while a previous context is in use, disable context-dependent
edits when appropriate, and refresh results after each successful revision.
`published` is true only when the current revision was published without
diagnostics. `hasPublished` remains true for a previous valid revision while a
new draft is pending, invalid, or fails to update. Hosts should clearly mark
previews based on that previous context as stale.
The standalone demo can open a text file and download the current draft,
including invalid drafts. It does not save to or watch a project file.

Quantity dimensions use the shared `ScalarDimension` type, exported by
`@choreo/expression-lsp` and `@choreo/expression-types`. It maps the supported
base-unit names (`meter`, `kilogram`, `second`, `ampere`, `kelvin`, `mole`,
`candela`, `currency`, `count`, and `radian`) to numeric exponents. Omitted
names mean zero, so `{}` is dimensionless. The expression client rejects
unknown base-unit names and non-integer exponents in analysis responses.

## Expression and geometry demo

From the repository root, build the native server and start the editor demo:

```powershell
pnpm demo:expression:build
```

This configures a Release build in `build-expression-demo` and builds only the
server. It requires CMake and a C++ toolchain; the first build may download
dependencies.
To use an already-built `choreo_expression_server` instead, run:

```powershell
pnpm demo:expression
```

The printed URL opens a CodeMirror editor alongside geometry handles for the
same expression. The geometry follows the text draft; handle edits update the
editor. A released handle retains its preview until the rewritten expression
has been analyzed. While geometry analysis refreshes after text edits, the
previous overlay remains visible but cannot be edited. Expressions without
supported geometry still show editor assistance and diagnostics. The
example context defines `width = 2 m`. Press Ctrl+Space for completion, Tab to navigate snippet
arguments, Enter to save, or Escape to discard changes.
The Variables editor starts with `width: Length = 2 m;`. Edits are parsed
locally and sent live to the service, which publishes only fully valid
documents. Invalid drafts retain the last valid context and show a warning.
The status shows when a revision is updating; Apply retries the current draft. Geometry and
expression assistance refresh after publication, and geometry edits are
disabled until their context is current. This demo does not persist documents.
The Shape and Representation selectors include regular polygons with inscribed and
circumscribed circles, flat shape constructors, editable polygons, and
examples of locked components and variable offsets.
If the server executable is outside the usual build locations, use
`pnpm demo:expression --server "<executable>"` or set `EXPRESSION_SERVICE_BIN`.
Press Ctrl+C to stop the demo and its WebSocket host.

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
`polygon-rectangle` for a polygon built from a center-and-size rectangle,
`rectangle-corners` for `Rectangle(corner, oppositeCorner)` (including inside
`Polygon(...)`), `circle` for the translation
and radius ellipse constructor, `regular-polygon-inscribed-circle` and
`regular-polygon-circumscribed-circle` for circle-based regular polygons, and
`standard` otherwise. Representation is
independent of whether components are editable. Component IDs use `x`, `y`,
and `heading` for poses, `center.*` and `size.*` for shapes, `corner.N.*` for
rectangle corners (`corner.0.heading` aligns the rectangle's local x axis;
dragging its handle rotates the rectangle about that corner), and `vertex.N.*`
for polygon vertices; circles use `radius`.
Polygon components are ordered as `vertex.0.x`, `vertex.0.y`, and so on.
Positions, sizes, and radii are meters, and headings are radians. The service
validates edits against the analyzed components and the client rejects missing
or unknown geometry types and representations.
Simple variable-plus-or-minus-literal offsets are draggable: edits adjust the
literal without replacing the variable.
Faded handles become more prominent on hover, focus, or drag, while their
backgrounds remain translucent. Arrows show editable directions, including
partially locked positions and rotated size axes. Rotation handles point outward
from their center and cross a small arc; locked handles show a lock. Cursors
indicate horizontal or vertical screen-aligned movement; other editable
handles use a grab cursor.
Hold Shift while dragging a position that can move on both axes to constrain
movement to the dominant x or y displacement in the geometry frame. The
constraint updates as the pointer moves and can be toggled during the drag;
single-axis handles retain their existing movement. Fading lines show the
available snap axes while Shift is held over the handle or during a drag.
Hold Shift while dragging a rotation handle to snap its orientation to the
nearest 5 degrees; a ring of marks shows the snapping directions during a drag
or while Shift is held over the handle. For an
inline polygon, orientation is the direction from the vertex-mean center to
its first noncentral vertex.
Editable handles are keyboard-focusable and show a focus ring; locked handles
are skipped. Arrow keys move positions in the geometry frame (right/left change
x, up/down change y), respecting locked axes. For size and radius handles,
right/up increase and left/down decrease along the shape's local axis; rotation
uses the same keys for positive/negative rotation. Each key press commits using
the same snapshot and freshness checks as a drag. The step is 0.1 m of handle
movement or 5 degrees of rotation; rectangle size changes by twice the handle
movement. Shift multiplies the step by 10, Alt divides it by 10, and both
modifiers may be combined. Handle previews and commits round changed positions
and sizes to 0.0001 meters and headings to 0.001 degree. Edited heading
literals are written in degrees; component values sent to the service remain
in radians. Sub-resolution moves that leave all components unchanged do not
commit. Typed expressions retain their precision.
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

The same combined demo can also be started with an existing
`choreo_expression_server` from the repository root:

```text
pnpm demo:geometry
```

The launcher searches common build locations. If the executable is elsewhere,
pass its actual path using `pnpm demo:geometry --server "<executable>"` or set
`EXPRESSION_SERVICE_BIN`. It verifies that the server starts, then launches
both the page and its connection-local WebSocket host. If port 4179 is in use,
the launcher chooses another port. Stop both servers with Ctrl+C.

This entry point starts with the rectangle example; the expression entry point
starts with a pose. Change the expression or select an example to try locked
components. Its WebSocket URL can be changed on the page. No Choreo project or
application server is required.

## Tests

From the repository root, install the pnpm workspace dependencies and build
`choreo_expression_server`. Then run:

```powershell
pnpm exec playwright install chromium
$env:EXPRESSION_SERVICE_BIN = "C:\path\to\choreo_expression_server.exe"
pnpm exec tsc --noEmit
node --test expression/ui/test/variables-editor.test.mjs
node --test expression/ui/test/variable-document-hook.test.mjs
node --test expression/ui/test/variable-document-demo.test.mjs
node --test expression/ui/test/variable-document-native.test.mjs
pnpm --filter @choreo/expression-language exec tsx --test test/*.test.ts
node --test expression/service/websocket/tests/host.test.mjs scripts/tests/geometry-demo.test.mjs
pnpm exec playwright test
```

Set `EXPRESSION_SERVICE_BIN` to the built executable so the native-service
browser tests run instead of being skipped.
