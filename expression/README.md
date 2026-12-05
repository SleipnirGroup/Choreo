# Expression engine

This project builds the ChaiScript fork used by Choreo's expression engine.
CMake fetches ChaiScript revision `f635b51e3f8e95868210edfc66fdbd8e475710f5`,
copies its headers into the build tree, and applies
`patches/chaiscript.patch`. The upstream BSD license is included in `patches`.
The original checkout is not modified.

Headers, sources, and tests are organized by their C++ namespaces, with
completion code under `choreo/expression/completion`.

The fork has no dependency on WPILib. It reuses LLNL units for runtime
quantities, dimension checking, unit names, and quantity-aware math bindings.
The separate `wpilib-expression` project supplies WPILib unit conversions,
geometry bindings, draft analysis, and editor metadata.

To build the fork's standalone tests:

```powershell
cmake -S .\expression -B .\expression\build
cmake --build .\expression\build
ctest --test-dir .\expression\build --output-on-failure
```

Main differences from the original ChaiScript include:

- The compatibility fix in `proxy_functions.hpp` replaces an invalid
  incomplete-type default initializer with `nullptr`. It does not change
  expression behavior.
- The parser can optionally retain explicit parentheses as AST nodes with
  source locations. This is disabled by default; callers that need an
  unoptimized syntax tree must also select `optimizer::No_Optimizer`.
- The opt-in expression syntax parses `^` as right-associative power, rather
  than ChaiScript's bitwise XOR, and retains implicit multiplication and
  numeric fractions as distinct AST nodes. The numeric fraction rule makes
  `2/3 m` a product, while `width/3 m` remains division by a product.
- Expression syntax does not accept line, block, or `#` comments. Source-based
  edits preserve whitespace and grouping without comment-handling logic.
- Expression-mode prefix operator source spans include the operator, enabling
  accurate source-based edits of signed expressions.
- Expression-mode number tokens do not consume adjacent unit identifiers.
  Bindings can identify unit names and map ambiguous function names, such as
  `min`, without hard-coding WPILib types into the parser.
- The default parser retains upstream syntax.
- Only the header library is copied into the build tree; Choreo supplies its
  own build and tests.

The fork exists to preserve Choreo's saved-expression semantics without
source-to-source rewriting and to support AST-aware editing. The
`choreo::expression` CMake target exposes `choreo/expression/syntax.hpp`:
`SyntaxTree::Parse` retains the source and an unoptimized native AST;
`Root`, `Span`, `Print`, `Replace`, and `Evaluate` provide tree access,
source offsets, source printing, grouped subtree replacement, and evaluation
in a caller-supplied ChaiScript engine. `ParseOptions` configures unit names
and function aliases. Replacements return a new tree and leave the original
unchanged. `DescribeParseError` exposes a parser error's message and optional
byte offset. Callers must validate the permitted AST subset before evaluation;
the generic syntax tree itself does not enforce read-only expressions.

`choreo/expression/quantity.hpp` exposes `Quantity` and `Dimension` as aliases
for LLNL's `precise_measurement` and `precise_unit`.
`choreo/expression/quantity_bindings.hpp` exposes the unit registry and
bindings for a caller-supplied ChaiScript engine. Call
`ConfigureQuantityBindings` once per engine and `ConfigureQuantityGlobals` to
register unit values. `QuantityParseOptions()` supplies the unit predicate and
the `min`/`max` function aliases needed for unit/function collision rules.
`ConstantRegistry()` supplies default dimensionless quantities, including
`pi` (`std::numbers::pi`), which `ConfigureQuantityGlobals` also registers.
These names are reserved; project variables and root namespaces cannot
override constants.

The WPILib binding's `EvaluationContext` supplies evaluation diagnostics,
dependency discovery, incomplete-draft analysis, and type, dimension, unit,
and function metadata. These binding-specific operations are separate from
the generic syntax tree API.

## Native completion

`choreo::expression_completion` is a separate native library. Its public
`choreo/expression/completion/completion.hpp` interface provides
`choreo::expression::completion::CompleteExpression`, which takes an expression,
a UTF-16 cursor, an optional expected type/dimension, and a
`choreo::expression::completion::Catalog`. It returns ranked completion items,
replacement edits and cursor positions, signature help, and static argument
diagnostics. The library uses the unoptimized native syntax tree
for receivers, nested calls, argument boundaries, and dimensional arithmetic.
For incomplete input it inserts a cursor placeholder and balances unfinished
delimiters before parsing; it never changes the original expression.

This target links only the parser headers: it does not link WPILib, LLNL units,
or quantity bindings, and never invokes an evaluator. The catalog contains
qualified variable names and declared types/dimensions, registered units,
function overloads, and type aliases/conversions. It contains no variable values
or initializers. Unknown types remain unknown rather than being evaluated.
WPILib-specific `Length`, `Angle`, and `Area` mappings are supplied by
`wpilib-expression-service`, not built into the completion engine.

The application builds catalogs from published project snapshots and persisted
variable declarations, without evaluating variable initializers. The React input
only requests results, renders assistance, and applies the supplied edits;
evaluation previews use the separate `expression-analysis` endpoint.

The completion library can also be installed independently with the CMake
component `choreo-expression-completion` and consumed using
`find_package(choreo-expression-completion CONFIG REQUIRED)`.

### LSP adapter used by the editor

The transport-independent native `choreo::expression_lsp` library lives in
[`expression-lsp/cpp`](../expression-lsp/cpp). It owns connection-local
protocol and document state, while completion remains independent of LSP,
JSON, transport, and evaluation. Choreo hosts it at
`/api/v1/expression-language-server`, with one JSON-RPC message per WebSocket
text frame. A reusable WPILib-backed service and stdio executable are described
in [`wpilib-expression-service`](../wpilib-expression-service). The browser
client and UI adapter are separate workspace packages.

Supported protocol operations are:

- `initialize`, `initialized`, `shutdown`, and `exit`.
- `textDocument/didOpen`, `textDocument/didChange`, and `textDocument/didClose`,
  using UTF-16 positions, full document synchronization, and increasing versions.
- `textDocument/completion`, returning typed items, text edits, plaintext
  documentation, and geometry-constructor/factory snippets with named argument
  tab stops when snippet support is negotiated. For example, completing
  each geometry constructor and `Inscribed`/`Circumscribed` factory offers a
  separate selectable item for every distinct overload. Each item inserts its
  matching argument defaults and tab stops, with flat forms ranked first.
  Labels use parameter names, adding types only to disambiguate otherwise
  identical labels. Duplicate type signatures appear only once.
- `textDocument/signatureHelp`, including active parameters and label ranges.
- `textDocument/publishDiagnostics`, with document versions for static syntax
  and argument diagnostics. These do not replace runtime evaluation previews.

Choreo documents use `choreo-expression://<open-project-uuid>/<editor-id>` URIs.
The Choreo host validates their project and supplies declared variable types/dimensions,
qualified names, units, overloads, and type aliases. Runtime variable values and
initializer expressions are not part of this catalog.

Language-specific settings are sent through
`workspace/didChangeConfiguration` as
`{ settings: { uri, expectedType?, expectedDimension?, automaticCompletion? } }`.
The expected result type/dimension supplies context for an individual input.
Automatic completion suppresses suggestions for already-complete tokens;
explicit Ctrl+Space requests do not. Unsupported `$/` notifications, including
cancellation of this synchronous engine, are ignored. Standard completion
trigger kinds override the `automaticCompletion` setting when present.

The stateless `POST /api/v1/projects/{projectId}/expression-completion` endpoint
is also available, but is not the editor's transport and does not speak LSP.

