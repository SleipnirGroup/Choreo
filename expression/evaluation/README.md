# Expression evaluation

`choreo-expression-evaluation` evaluates read-only expressions containing quantities,
units, variables, and WPILib geometry. It also provides analysis and
source-preserving edits for applications that let users write expressions or
manipulate geometry.

The [expression core](../core) supplies the parser, LLNL runtime
quantities, and unit arithmetic without depending on WPILib. This library adds
WPILib unit conversions, geometry bindings, variable management, and
editor-facing analysis and editing.

## Dependencies

- WPILib `2027.0.0-alpha-8` native binaries and headers
- The local [ChaiScript fork](../core) based on revision `f635b51e3f8e95868210edfc66fdbd8e475710f5`
- ChaiScript Extras revision `dd116d732159e38a70214b8dc9eefd243bab17e5`
- LLNL units revision `v0.13.1`
- CMake 3.21 or newer and a C++23 compiler

The CMake project uses an existing `wpimath::wpimath` target or installed WPILib
package when available. Otherwise, it downloads SHA-256-verified WPILib
headers and shared libraries from Artifactory. The prebuilt binaries support
Windows and Linux x86-64 and ARM64, and universal macOS. Use a toolchain and
C++ runtime compatible with the WPILib binaries; Windows requires an
MSVC-compatible toolchain. Debug and release configurations use matching
WPILib binaries. An unsupported platform or a download failure is an error,
not an implicit source build.

To build WPILib from the same tag instead, configure with
`-DCHOREO_WPILIB_SOURCE_BUILD=ON`; this fetches Eigen revision
`b7f6aed1b9974fd56cce651b4ff059c3bfc67782`. An already available WPILib target
or installed package still takes precedence. The other external dependencies
are fetched separately. On Windows, configure from an environment with the
compiler, Windows SDK resource compiler, and MSVC libraries available.

## Build and Install

```powershell
cmake -S .\expression\evaluation -B .\expression\evaluation\build -G Ninja `
  -DCMAKE_C_COMPILER="C:\path\to\clang-cl.exe" `
  -DCMAKE_CXX_COMPILER="C:\path\to\clang-cl.exe"
cmake --build .\expression\evaluation\build
ctest --test-dir .\expression\evaluation\build --output-on-failure
cmake --install .\expression\evaluation\build --prefix C:\path\to\expression-install
```

Use the [unified build](../README.md) to include language server and service
tests.

To build and run the variable-replacement benchmark, configure with
`-DCHOREO_EXPRESSION_EVALUATION_BUILD_BENCHMARKS=ON`, build the
`choreo_expression_evaluation_setup_replacement_benchmark` target, then run that executable.
It reports variable replacement and evaluation times for batches of 100, 500,
and 1,000 expressions over three replacements.

The exported target is `choreo::expression_evaluation`. A consumer uses
`find_package(choreo-expression-evaluation CONFIG REQUIRED)` and links that target. For
an installation built with the prebuilt WPILib binaries, the package finds an
installed WPILib or downloads the same pinned binaries if no WPILib target is
available. Any WPILib target or package supplied by the consumer must match
the version and ABI used to build the installation. For an installation built
against another WPILib, the consumer must provide that matching
`wpimath::wpimath` target or installed package.
The consumer must also provide the other exported dependencies, including LLNL
units and `wpilib-extras`. Applications must deploy the WPILib shared
libraries alongside their own binaries as required by their platform.

## Getting started

An `EvaluationContext` holds the variables available to expressions.
`evaluate` returns an LLNL measurement, which carries both a numeric value and
its dimension. An optional expected dimension checks the result; `in` converts
it to a requested compatible unit.

```cpp
#include <choreo/expression/evaluation/expression.hpp>
#include <wpi/units/length.hpp>

wpilib::expression::EvaluationContext context;
auto length = wpilib::expression::from(1.0, units::precise::m).units();
auto distance = context.evaluate("2 m + 3 ft", length);
auto meters = wpilib::expression::in(distance, units::precise::m);
if (meters) {
  double value_in_meters = *meters;
}
```

Use `evaluate_boolean` for comparisons and typed methods such as `evaluate_pose`,
`evaluate_translation`, and `evaluate_polygon` for native WPILib geometry.
Geometry components, including polygon vertices, must be finite when stored or
returned by typed evaluation; non-finite scalar quantities remain supported.

## Variables and contexts

Choose a way to populate the context according to where values come from:

- `set_variable` supplies a value directly, without a structured ID or source
  expression. It accepts quantities and native WPILib geometry, including
  `Polygon2d`.
- `set_variables` replaces a collection of definitions with stable IDs, optional
  namespace paths, names, and expressions. Use this for structured project
  variables.
- `evaluate_variable_document` parses declarations and returns
  diagnostics for each declaration plus a context containing all successful
  independent declarations.

Variable rules:

- The first value establishes a variable's declared type: a quantity is fixed
  to its base dimension, while geometry is fixed to its concrete type.
- Replacements must preserve that declaration. Failed updates leave the
  previous context intact.
- Root variable and namespace names cannot shadow units, constants, functions,
  or geometry constructors; nested namespace members may use those names.

### Structured variables and namespaces

`set_variables` manages structured definitions:

- Dependencies are resolved before evaluation, so definitions may be provided
  in any order. Unknown names and cycles are rejected.
- Namespace paths are metadata, not script blocks. Use qualified dotted names
  such as `field.starting.origin` in expressions, including initializers in
  the same namespace.
- Replacing definitions is atomic. Optional expected type and dimension fields
  can validate a persisted declaration.

```cpp
context.set_variables({
    {"origin-id", "field.starting", "origin", "Pose(0 m, 0 m, 0 deg)"},
    {"position-id", "field.target", "position",
     "field.starting.origin.Translation()"},
    {"distance-id", "", "distance", "2 m"},
    {"target-id", "", "target", "Pose(3 m, 4 m, 90 deg)"},
});
auto origin = context.evaluate_pose("field.starting.origin");
auto result = context.evaluate("distance + target.X()");
```

```cpp
context.rename_variable("distance-id", "length");
auto references = context.find_references("distance-id");
```

### C++ variable declaration documents

Include `choreo/expression/evaluation/variable_document.hpp` for the
document-oriented API. It supports semicolon-terminated declarations with
inferred types (`width = 24 in;`) or explicit type annotations, using
`Number`, `Length`, `LinVel`, `LinAcc`, `Angle`, `AngVel`, `AngAcc`, `Time`,
`Mass`, `Torque`, `MoI`, `Current`, `KT`, `KV`, geometry types (`Pose`,
`Translation`, `Polygon`, `Rotation`, `Transform`, `Rectangle`, and `Ellipse`),
and `Quantity("unit-expression")`. Namespaces use `namespace name { ... }`;
line and block comments and multiline declarations are accepted.

```cpp
auto document = wpilib::expression::evaluate_variable_document(R"(
    wheelbase: Length = 24 in;
    namespace robot {
      track = wheelbase * 2;
      origin: Pose = Pose(0 m, 0 m, 0 deg);
    }
)");
for (const auto& declaration : document.declarations) {
  if (declaration.diagnostic) {
    // Diagnostic range is a half-open byte range in the original document.
  }
}
auto evaluated_context = document.context;
```

`VariableDocumentResult::definitions` contains the resulting context's
evaluated definitions; `context` is the corresponding usable evaluation
snapshot. A failed declaration does not discard independent successful
declarations. The first declaration of a qualified name owns it even if it is
malformed or fails evaluation; dependents receive an unavailable-dependency
diagnostic. A nested variable may have the same name as a variable in an
enclosing namespace. References use full paths from the document root:
`robot.track` inside or outside `robot`,
and a bare name for a root variable. Initializers can reference only earlier
declarations, so self-references and forward references are rejected.
Dependents of an invalid declaration remain unavailable. Built-in names,
including unit names, constants, and functions, are reserved for both
variables and namespace names at every level. Structured definitions already in the
optional base context are replaced rather than retained; directly assigned
`set_variable` values remain as base globals unless the document owns their root
name. Prior values and types never fall back after failure or replacement.
An omitted annotation infers geometry type or quantity dimension from the
initializer on each valid evaluation. An explicit annotation checks the result.
`KT` means torque/current (`N*m/A`), and `KV` means voltage/angular velocity
(`V*s/rad`). `Quantity` annotations use LLNL unit syntax inside the quoted
text and reject invalid units. Recovery also recognizes a following declaration
or namespace when a semicolon is missing. A missing-semicolon diagnostic points
at that next token, the closing brace, or the end of the document. Other errors
in the incomplete declaration remain visible. Diagnostic ranges are half-open
UTF-8 byte ranges, not editor UTF-16 offsets; some diagnostics use whole
declaration ranges.

Related operations:

- `get_variables` returns definitions, declared types, dimensions, and cached
  values.
- `find_references` returns IDs of directly dependent variables.
- `rename_variable` preserves the ID and declared type and rewrites references
  in the context's variable definitions. Expressions stored elsewhere are the
  application's responsibility.

### Source renaming

For expressions stored outside the context's variable definitions, use
`rename_variable_references` with the old and new names:

```cpp
auto renamed_expression = wpilib::expression::rename_variable_references(
  "width * 2", "width", "trackWidth");
```

When renaming:

- The source-renaming functions return new values; they do not modify
  application data. Rewrite and validate every affected stored expression,
  then publish the replacement data and context together.
- `rename_variable` rejects a name collision in the context. Source rewriting
  does not resolve names, so an existing unresolved reference to the new name
  can acquire a meaning after the rename; validate the results.
- Rewriting uses the native AST and preserves whitespace, strings, member names,
  and function names. It does not evaluate or resolve identifiers and rejects
  empty, incomplete, or syntactically invalid input.
- Use `rename_qualified_variable_references` for qualified references.

### Context copies and concurrency

- Copied contexts share their engine cache, but their variables are
  copy-on-write: changing one copy does not change the other.
- Concurrent evaluation of copies is serialized through the shared engine
  cache. Do not mutate a context concurrently with other accesses to that same
  context object.

## Analysis and metadata

- `Analyze` evaluates a draft without changing the context. It reports its
  value, type, quantity dimension, and directly referenced variable IDs, or a
  diagnostic classified as incomplete, syntax, or evaluation. An editor can
  use this to show feedback without treating an unfinished expression as a
  successful evaluation.
- `get_expression_metadata` reports registered variables, units and their base
  dimensions, and read-only function overloads for features such as completion
  and signature help. WPILib length, angle, and area parameters and results use
  the readable names `Length`, `Angle`, and `Area`; LLNL measurements are
  reported as `Quantity`.

## Quantities and conversions

A quantity's dimension describes what it measures, independently of its unit:
for example, meters and feet are both lengths. Arithmetic checks dimensions,
so adding two lengths works but adding a length and an angle does not.

`try_as<UnitValue>(measurement)` converts to a compatible linear WPILib `unit_t`
container and returns `std::optional<UnitValue>`; the output-parameter overload
returns `false` on incompatibility:

```cpp
auto distance = context.evaluate("1 m");
if (auto feet = wpilib::expression::try_as<wpi::units::foot_t>(distance)) {
  double valueInFeet = feet->value();
}

wpi::units::radian_t angle;
bool converted = wpilib::expression::try_as(context.evaluate("90 deg"), angle);
```

The conversion checks the full WPILib base-dimension signature. Non-linear WPI
scales, unsupported runtime dimensions, and dimension mismatches are not
converted.

`in` returns `std::expected<double, Error>`; an incompatible dimension returns
`IncompatibleDimensionError`. Use `error_message` to format an error.

## Expression syntax

- The evaluator accepts a single read-only expression using supported operators
  and functions. Assignments, declarations, and other script operations are
  rejected. For example, `2 m + 3 ft` is an expression; `distance = 2 m` is not.
- Expressions do not support line, block, or `#` comments. Comment syntax is
  rejected by parsing rather than stripped or preserved during edits.

### Multiplication and precedence

- Implicit multiplication works with variables, units, and grouped expressions:
  `2width`, `width height`, `(width + 1) m`, and `2(width + 1)` are products.
  `width(...)` is still parsed as a function call.
- Powers bind more tightly than implicit multiplication, which in turn binds
  more tightly than explicit multiplication and division.
- Implicit multiplication binds more tightly than explicit division:
  `2/3 m` means `2 / (3 * m)`. Use `(2.0/3) m` for `(2 / 3) * m`.

### Units and functions

Bare unit suffixes include `2 m`, `90 deg`, `6000 RPM`, `2 m/s^2`, and
`0.018 N*m/A`. Parentheses, scientific notation, explicit multiplication,
division, and integer powers are supported. Addition, subtraction,
comparisons, and powers validate dimensions.

The ChaiScript math extra supplies scalar math functions. Quantity overloads
add dimension-aware behavior:

- Absolute value, rounding, same-dimension remainders and extrema, and `hypot`
  preserve dimensions. `min` and `max` check operand dimensions.
- `sqrt` and `cbrt` require dimension exponents divisible by their root degree.
- Transcendental functions require dimensionless quantities, except
  trigonometric functions, which also accept angles, and `atan2`, which accepts
  matching dimensions and returns an angle.

The bounded unit registry includes common Choreo/FRC engineering units:
`m`, `mm`, `cm`, `km`, `in`, `ft`, `yd`, `mi`; `s`, `ms`, `us`, `minute`, `hr`;
`kg`, `g`, `lb`; `A`, `mA`; `rad`, `deg`, `turn`, `rev`; `N`, `lbf`, `V`,
`mV`, `kV`, `Hz`, `kHz`, `W`, `kW`, `J`, `kJ`, `C`, `Pa`, `kPa`, `psi`,
`ohm`, `Ohm`, `Nm`, and `RPM`/`rpm`. Symbols are case-sensitive. Compound
unit expressions accept `*`, `/`, and integer exponents with magnitude up to
16. Unit names are reserved and cannot be reused as root variable names.
Unknown unit suffixes, incompatible dimensions, divide-by-zero, and invalid
geometry dimensions are rejected; non-finite scalar results are preserved.

## Geometry expressions

Geometry expressions construct and operate on native WPILib values:

- `Translation` represents a position or displacement.
- `Rotation` represents an angle; `Pose` combines a translation and rotation.
- `Transform` describes a change in pose.
- `Rectangle`, `Ellipse`, and `Polygon` represent shapes.

Constructors and commonly used properties and methods are available, with
geometry arguments checked at the scalar-to-WPILib boundary.

Shape operations include containment, intersection, distance, nearest point,
transforms, and rotation. An ellipse's `FocalPoints()` returns two points
accessible with `[0]` and `[1]`.

For convenience, `Pose` supports `Distance(otherPose)` using its translation;
this ignores rotation. For a pose's norm, use `pose.Translation().Norm()` or
`pose.Translation().SquaredNorm()`.

### Constructors

`Pose` and `Transform` both accept these constructor forms:

```text
Pose()
Pose(angle)
Pose(Rotation(angle))
Pose(x, y)
Pose(Translation(x, y))
Pose(Translation(x, y), angle)
Pose(Translation(x, y), Rotation(angle))
Pose(x, y, angle)
Pose(x, y, Rotation(angle))
```

Replace `Pose` with `Transform` for the same forms. Angles must be angle
quantities, such as `90 deg`; coordinates must be length quantities, such as
`2 m` or `50 cm`. Omitted translation or rotation is zero. These overloads
provide constructor convenience without adding global implicit conversions.
Geometry handles edit explicitly supplied literal components and supported
offsets while leaving omitted components locked. `Transform(initialPose,
finalPose)` remains available.

Several other constructors accept flat scalar forms to avoid wrapping
coordinates in another geometry value:

```text
Translation(radius, angle)
Rectangle(width, height)
Rectangle(x, y, width, height)
Rectangle(x, y, heading, width, height)
Ellipse(x, y, radius)
Ellipse(x, y, xSemiAxis, ySemiAxis)
Ellipse(x, y, heading, xSemiAxis, ySemiAxis)
Inscribed(x, y, heading, radius, vertexCount)
Circumscribed(x, y, heading, radius, vertexCount)
```

Coordinates, radii, and sizes are length quantities; headings and angles are
angle quantities. Rectangle dimensions are full widths, while ellipse
dimensions are semi-axes. The two-argument rectangle is centered at the zero
pose. The four-argument rectangle form uses a center and
full widths, not opposite corners; use `Rectangle(corner, oppositeCorner)` for
the corner representation. Its `corner` is a `Pose` whose heading aligns the
rectangle's local x axis, and `oppositeCorner` is a `Translation` in the same
frame, for example `Rectangle(Pose(2 m, 1 m, 20 deg), Translation(6 m, 4 m))`.
Flat rectangle, ellipse, and regular-polygon forms
are supported by geometry handles, which edit explicitly supplied literal
components and keep omitted components locked.

`Polygon(rectangle)` converts a rectangle into four vertices in local
`(+x,+y)`, `(+x,-y)`, `(-x,-y)`, `(-x,+y)` order. Geometry handles retain
the rectangle's center, size, or corner controls instead of vertex editing.

### Regular polygons

- `Inscribed(center, radius, vertices)` creates a regular polygon tangent to
  the circle of the given radius. The `Pose` center's heading points toward
  the midpoint of an edge.
- `Circumscribed(center, radius, vertices)` places all vertices on the circle,
  with the center heading toward the first vertex.

Both return native `Polygon` values. Radius must be a positive finite length;
vertex count must be a dimensionless integer from 3 to 4096.

```text
Inscribed(Pose(3 m, 2 m, 30 deg), 1 m, 6)
Circumscribed(Pose(3 m, 2 m, 30 deg), 1 m, 6)
```

Geometry handles expose `center.x`, `center.y`, `center.heading`, `radius`, and
`vertexCount`, rather than individual vertices. Edits preserve the constructor,
untouched arguments, and supported variable offsets. Insertion and removal of
individual vertices require an explicit inline vertex array instead.

### Operations and lists

- Planar geometry values support WPILib's arithmetic and equality operators.
  Scaling accepts finite dimensionless scalars; division by zero is rejected.
- `Translation::Angle()` returns a rotation and rejects translations whose
  direction is undefined.
- Pose and translation `Nearest()` accept non-empty inline lists, for example
  `origin.Nearest([Pose(), target])`. A variable can also be defined from a
  translation list such as `[Translation(0 m, 0 m), Translation(3 m, 4 m)]`;
  its elements can be indexed and used with `Nearest`.

## Editing geometry expressions

Geometry editing maps an evaluated shape back to the source expressions that
produced its components. A host can use this mapping for graphical handles:
inspect which components are editable, request new values, and store the
returned expression. Editing rewrites source rather than mutating a WPILib
object or a referenced variable.

### Geometry handles

`EvaluationContext::analyze_geometry_handles` evaluates geometry and describes
its scalar components: each has an ID, evaluated value, `editable` flag, and
reason when locked. `edit_geometry_handles` accepts component IDs and desired
values and returns rewritten source or an error. Lengths are in meters, headings
in radians, and regular polygon vertex counts are unitless.
Heading edits may opt into `format_degrees` to write the changed literal,
including a variable offset, in degrees rounded to 0.001 degree.

Component IDs depend on the representation:

| Geometry | Component IDs |
| --- | --- |
| Translation | `x`, `y` |
| Rotation | `heading` |
| Pose or transform | `x`, `y`, `heading` |
| Rectangle | `center.x`, `center.y`, `center.heading`, `size.x`, `size.y`; corner form also exposes `corner.0.x`, `corner.0.y`, `corner.0.heading`, `corner.1.x`, `corner.1.y` |
| Ellipse | Center components as above, plus `radius` for a circle or `size.x` and `size.y` for other ellipses |
| Regular polygon | Center components as above, `radius`, `vertexCount` |
| Other polygon | `vertex.0.x`, `vertex.0.y`, and corresponding IDs for each subsequent vertex |

Locking and editing rules:

- Locking applies to individual components, not necessarily the entire
  geometry. A locked component remains visible and can change when its
  dependencies change, but cannot be changed through `edit_geometry_handles`.
- An edit to a locked, unknown, or duplicate component rejects the entire
  batch. Unselected source is preserved, although derived component values can
  change when an editable component changes.

Supported forms include Cartesian translations, poses and transforms, rotations,
pose-based and flat rectangles and ellipses, two-corner rectangles,
circles, regular polygons, and inline polygon vertices:

- A supplied component made from numeric literals, unit symbols, and
  supported arithmetic is editable.
- A bare variable reference, omitted constructor component, or unsupported
  computed expression is locked. In `Pose(width, 2 m, 90 deg)`, `x` is locked
  while `y` and `heading` are editable; in `Pose(1 m, 2 m)`, the omitted
  heading is locked.
- A geometry variable such as `somePose` exposes its evaluated components but
  does not expose editable constructor arguments. Polar translations similarly
  expose locked Cartesian `x` and `y`, rather than treating their radius and
  angle as Cartesian arguments.
- Supported [variable offsets](#variable-offsets) are an exception: their
  literal part can be edited without replacing the variable.

Analysis reports representation independently of editability:

- A circle with a locked radius remains a circle.
- A corner rectangle exposes its corner pose and opposite corner while its
  derived center and size are locked.
- Rectangle sizes are full widths; ellipse sizes are semi-axes.

Edits reject non-finite values, negative rectangle sizes, non-positive ellipse
sizes or radii, and regular polygon vertex counts outside the integer range 3
to 4096.

#### Variable offsets

A component with one registered variable reference and a literal offset is an
exception to the variable lock:

- Supported forms are `variable + literal`, `literal + variable`,
  `variable - literal`, and `literal - variable`, including namespaced
  variables and parenthesized expressions.
- The offset must have the component's dimension. Literal arithmetic is
  supported, but another variable or a more complex variable expression is not.
  For example, `width + other`, `width * 2`, and `width + 1 m + 2 m` remain
  locked.

An edit specifies the desired **total component value**, not a new offset.
The engine adjusts only the literal, preserving the variable reference and its
dependency. For example, with `width = 2 m`, editing `x` in
`Translation(width + 1 m, 0 m)` to `1 m` produces
`Translation(width - 1 m, 0 m)`. If `width` later becomes `3 m`, `x` becomes
`2 m`; the edit does not freeze the result or modify the variable. The same
rule applies when the variable is subtracted: with `width = 2 m`, editing
`Translation(1 m - width, 0 m)` to `x = -3 m` produces
`Translation(-1 m - width, 0 m)`.

When rewriting an offset:

- Replacement lengths are written in meters and angles in radians, regardless
  of the original unit. Untouched source and surrounding parentheses are
  preserved.
- A negative right-hand offset switches the binary operator, so `width + -1 m`
  is written as `width - 1 m`.
- The rewritten expression is reparsed and reevaluated before it is returned.

The host must bind each edit to the expression and variable-context revision
used for analysis, and verify both again before committing the returned source.

#### Polygon vertices

For inline translation-array polygons:

- `can_insert_vertex` indicates that `insert_polygon_vertex` can insert an editable
  literal at an edge's evaluated midpoint. The zero-based edge index names its
  starting vertex; the final edge closes the polygon. Existing vertex
  expressions are preserved.
- `remove_polygon_vertex` removes one inline vertex without changing the others,
  and rejects removals that would leave fewer than three vertices.
