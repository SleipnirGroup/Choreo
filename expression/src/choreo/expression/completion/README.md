# Expression completion

This library helps an editor suggest expressions while a user is still typing.
It answers questions such as "what names can go here?", "which function
argument is being edited?", and "what text should replace the partial name?"
It uses Choreo's expression parser and declarations supplied by the host; it
does not evaluate the expression or read variable values.

The public entry point and data structures are in
[completion.hpp](../../../../include/choreo/expression/completion/completion.hpp).
The library produces data for an editor or language server; it does not display
the suggestions or implement the Language Server Protocol (LSP) itself.

## Inputs and outputs

The host calls `CompleteExpression` with:

- A **request**: the expression text, cursor position, whether completion was
  explicitly requested, and an optional expected result type.
- A **catalog**: the names and declared types of variables and units, type
  aliases, and function overloads. An overload is one allowed parameter and
  return type signature for a function. For a method, the receiver is the
  first catalog parameter even though the user writes it before the dot.

The result can contain completion **items**, available call **signatures** and
the active parameter, syntax or argument diagnostics, and the text of a member
receiver. An item has a label and detail for display plus an **edit**: a range
to replace, replacement text, and the resulting cursor position. Some
constructor edits also offer an LSP snippet with placeholders for navigating
between arguments. The host chooses how to present and apply this information.

## Example results

These examples use the catalog in
[completion_test.cpp](../../../../tests/choreo/expression/completion/completion_test.cpp).
The JSON-like excerpts show selected fields, not complete serialized results.
`|` marks the cursor in the examples; it is not part of the expression. All
positions are zero-based UTF-16 code-unit offsets.

### Completing a constructor

For `Pos|X`, the expression is `PosX`, the cursor is `3`, and the expected
type is `Pose`. One item is:

```json
{
  "label": "Pose(x, y, heading)",
  "kind": "Constructor",
  "signatures": ["Pose(x: Length, y: Length, heading: Angle) -> Pose"],
  "edit": {
    "start": 0,
    "end": 4,
    "text": "Pose(0 m, 0 m, 0 rad)",
    "cursor": 8,
    "snippetText": "Pose(${1:0 m}, ${2:0 m}, ${3:0 rad})$0"
  }
}
```

Applying the plain-text edit replaces all of `PosX`, not just `Pos`, and puts
the cursor after the first default argument. Other `Pose` overloads can appear
as separate items.

### Completing a unit

For `1r|zzz`, the expression is `1rzzz`, the cursor is `2`, and the expected
type is `Angle`. The `rad` item includes:

```json
{
  "label": "rad",
  "kind": "Unit",
  "detail": "radian",
  "edit": { "start": 1, "end": 5, "text": "rad", "cursor": 4 }
}
```

Applying the edit produces `1rad`: the numeric prefix is preserved and the
whole partial unit is replaced. The catalog also contains `rpm`, but it is
excluded here because angular velocity is not an angle.

### Showing signature help

For `Pose(Translation(1 m, 2 m), |`, the already-written first argument narrows
the `Pose` overloads. The result includes:

```json
{
  "activeParameter": 1,
  "signatures": [
    { "name": "Pose", "parameterTypes": ["Translation", "Angle"] },
    { "name": "Pose", "parameterTypes": ["Translation", "Rotation"] }
  ]
}
```

The active parameter index is zero-based, so `1` identifies the second
argument. The expression is incomplete, but recovery still provides signature
help.

## From unfinished text to suggestions

An expression being edited often cannot be parsed as-is. The library separates
analysis of the original text from a temporary parse used to understand the
cursor:

1. Find the complete identifier around the cursor. The part before the cursor
   is the prefix used for matching, but accepting a suggestion replaces the
   entire identifier, including any suffix after the cursor. For `2.5r`, the
   number is kept separate from the unit prefix `r`.
2. Parse the original expression for syntax and statically identifiable argument
   errors. The library does not offer identifier completions inside a quoted
   literal.
3. Replace the token with a unique synthetic identifier marking the cursor and
   parse that temporary text. If parsing fails, retry with the text after the
   token removed and missing parentheses or brackets appended. This recovery
   is only for understanding completion context; it does not edit the user's
   expression.
4. Walk the parsed syntax tree from the marker outward to find the surrounding
   member access, call, and active argument. For example, in
   `Pose(1 m, 2 m, 0 r|`, where `|` represents the cursor, the third argument
   supplies the context for completing `r`.
5. Infer what is known about the context, select and rank catalog candidates,
   and format the results as editor-facing items and edits.

Recovery is deliberately limited: if the temporary expression still cannot be
parsed, there may be no suggestions. A diagnostic on the original expression
can coexist with useful suggestions from the recovered expression.

## Types, dimensions, and overloads

The completion engine performs **static type inference**: it examines syntax
and catalog declarations rather than executing code. For example, it can use a
function's declared return type to suggest members of a nested call. It can
also use argument types before the cursor to narrow the overloads shown in
signature help and infer the expected type of the current argument. Missing
or ambiguous information remains unknown rather than being treated as an
error.

A quantity's **dimension** describes what it measures independently of a
particular unit. It is represented as a map from base-unit names to integer
exponents: length has `{"meter": 1}`, while speed has
`{"meter": 1, "second": -1}`. An empty map means dimensionless; a missing
dimension means unknown. Catalog aliases such as `Length` can resolve to a
`Quantity` with a known dimension.

For supported arithmetic, the engine infers dimensions from operands:
multiplication adds exponents, division subtracts them, and supported integer
powers multiply them. Unknown or overflowing results are not assumed to be
valid or invalid. In a numeric unit context, a known expected dimension helps
exclude incompatible units: an angle argument can suggest `rad` without
suggesting angular velocity `rpm`. If the relevant dimensions are unknown or
ambiguous, the engine avoids filtering on them.

Argument diagnostics use the same static information to report a known
incompatible argument. They are not a substitute for runtime evaluation or its
diagnostics.

## Candidate selection and edits

Candidates come from the catalog, subject to the cursor context. A qualified
variable prefix such as `field.` is handled as a namespace when catalog
variables have that prefix; otherwise dot completion uses the inferred
receiver type to find compatible methods. Unit contexts restrict the candidates
to applicable units and variables. In ordinary contexts, suggestions can
include variables, units, functions, and constructors.

Names are matched against the typed prefix without case sensitivity. For
non-member results, expected types influence ranking, with exact-case matches
preferred within a rank. Automatic completion stays quiet on an empty
non-member prefix and when an eligible exact name is already typed; a manual
request can show suggestions in those cases. Some geometry constructors and
factories offer separate overload items with default arguments and snippet tab
stops.

The input expression is UTF-8, and parser spans are byte offsets. The request
cursor and returned edit positions are absolute UTF-16 code-unit offsets, as
used by browser inputs and the LSP default. The conversion helpers assume
valid UTF-8; they reject a cursor outside the expression or in the middle of a
UTF-16 surrogate pair.

## Code map

- [completion.cpp](completion.cpp) orchestrates the request and result.
- [context.cpp](context.cpp) finds tokens and recovers and inspects the syntax
  tree around the cursor.
- [types.cpp](types.cpp) infers types and dimensions and checks arguments.
- [candidates.cpp](candidates.cpp) selects overloads and ranks candidates.
- [format.cpp](format.cpp) creates display information, edits, and snippets.
- [utf.cpp](utf.cpp) converts between UTF-8 byte and UTF-16 code-unit offsets.
- [completion_test.cpp](../../../../tests/choreo/expression/completion/completion_test.cpp)
  exercises the behavior through the public API.
