# Expression engine

This project builds the ChaiScript fork used by Choreo's expression engine.
CMake fetches ChaiScript revision `f635b51e3f8e95868210edfc66fdbd8e475710f5`,
copies its headers into the build tree, and applies
`patches/chaiscript.patch`. The upstream BSD license is included in `patches`.
The original checkout is not modified.

Headers, sources, and tests are organized by their C++ namespaces.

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
`SyntaxTree::parse` retains the source and an unoptimized native AST;
`root`, `span`, `print`, `replace`, and `evaluate` provide tree access,
source offsets, source printing, grouped subtree replacement, and evaluation
in a caller-supplied ChaiScript engine. `ParseOptions` configures unit names
and function aliases. Replacements return a new tree and leave the original
unchanged. `describe_parse_error` exposes a parser error's message and optional
byte offset. Callers must validate the permitted AST subset before evaluation;
the generic syntax tree itself does not enforce read-only expressions.

`choreo/expression/quantity.hpp` exposes `Quantity` and `Dimension` as aliases
for LLNL's `precise_measurement` and `precise_unit`.
`choreo/expression/quantity_bindings.hpp` exposes the unit registry and
bindings for a caller-supplied ChaiScript engine. Call
`configure_quantity_bindings` once per engine and `configure_quantity_globals`
to register unit values. `quantity_parse_options()` supplies the unit predicate
and the `min`/`max` function aliases needed for unit/function collision rules.
`constant_registry()` supplies default dimensionless quantities, including
`pi` (`std::numbers::pi`), which `configure_quantity_globals` also registers.
These names are reserved; project variables and root namespaces cannot
override constants.

The WPILib binding's `EvaluationContext` supplies evaluation diagnostics,
dependency discovery, incomplete-draft analysis, and type, dimension, unit,
and function metadata. These binding-specific operations are separate from
the generic syntax tree API. For geometry component locking and offset editing,
see [Geometry handles](../wpilib-expression/README.md#geometry-handles).
