# Expression engine

This project builds the ChaiScript fork used by Choreo's expression engine.
CMake fetches ChaiScript revision `f635b51e3f8e95868210edfc66fdbd8e475710f5`,
copies its headers into the build tree, applies `patches/chaiscript.patch`, and
adds `patches/chaiscript_document_parser.hpp` to the fork. The upstream BSD license is included in `patches`.
The original checkout is not modified.

Headers, sources, and tests are organized by their C++ namespaces.

The fork has no dependency on WPILib. It reuses LLNL units for runtime
quantities, dimension checking, unit names, and quantity-aware math bindings.
The separate `choreo-expression-evaluation` project supplies WPILib unit conversions,
geometry bindings, draft analysis, and editor metadata.

To build the fork's standalone tests:

```powershell
cmake -S .\expression\core -B .\expression\core\build
cmake --build .\expression\core\build
ctest --test-dir .\expression\core\build --output-on-failure
```

Main differences from the original ChaiScript include:

- The compatibility fix in `proxy_functions.hpp` replaces an invalid
  incomplete-type default initializer with `nullptr`. It does not change
  expression behavior.
- The parser can optionally retain explicit parentheses as AST nodes with
  source locations. This is disabled by default; callers that need an
  unoptimized syntax tree must also select `optimizer::No_Optimizer`.
- The opt-in expression syntax parses `^` as right-associative power, rather
  than ChaiScript's bitwise XOR, and retains implicit multiplication as a
  distinct AST node.
- Expression syntax does not accept line, block, or `#` comments. Source-based
  edits preserve whitespace and grouping without comment-handling logic.
- Expression-mode prefix operator source spans include the operator, enabling
  accurate source-based edits of signed expressions.
- Expression-mode number tokens do not consume adjacent unit identifiers.
  Bindings identify unit names without hard-coding WPILib types into the
  parser.
- The default parser retains upstream syntax.
- The separate `chaiscript::parser::Document_Parser` parses typed variable
  documents, retaining declaration byte ranges and expression ASTs while
  recovering malformed declarations at subsequent declarations, semicolons,
  or namespace braces. It
  does not execute declarations; type and unit validation belong to the
  evaluator. Initializer AST locations are relative to the comment-masked
  initializer text.
- Only the header library is copied into the build tree; Choreo supplies its
  own build and tests.

The fork exists to preserve Choreo's saved-expression semantics without
source-to-source rewriting and to support AST-aware editing. The
`choreo::expression` CMake target exposes `choreo/expression/syntax.hpp`:
`SyntaxTree::parse` retains the source and an unoptimized native AST;
`root`, `span`, `print`, `replace`, and `evaluate` provide tree access,
source offsets, source printing, grouped subtree replacement, and evaluation
in a caller-supplied ChaiScript engine. `ParseOptions` configures unit names.
Replacements return a new tree and leave the original
unchanged. `describe_parse_error` exposes a parser error's message and optional
byte offset. Callers must validate the permitted AST subset before evaluation;
the generic syntax tree itself does not enforce read-only expressions.

`choreo/expression/quantity.hpp` exposes `Quantity` and `Dimension` as aliases
for LLNL's `precise_measurement` and `precise_unit`.
`choreo/expression/quantity_bindings.hpp` exposes the unit registry and
bindings for a caller-supplied ChaiScript engine. Call
`configure_quantity_bindings` once per engine and `configure_quantity_globals`
to register unit values. `quantity_parse_options()` supplies the unit predicate. The minute unit is
spelled `minute`, avoiding a collision with the `min` function.
`constant_registry()` supplies default dimensionless quantities, including
`pi` (`std::numbers::pi`), which `configure_quantity_globals` also registers.
These names are reserved; project variables and root namespaces cannot
override constants.

The WPILib binding's `EvaluationContext` supplies evaluation diagnostics,
dependency discovery, incomplete-draft analysis, and type, dimension, unit,
and function metadata. These binding-specific operations are separate from
the generic syntax tree API. For geometry component locking and offset editing,
see [Geometry handles](../evaluation/README.md#geometry-handles).

Text editing assistance is implemented in the [TypeScript language package](../language).
