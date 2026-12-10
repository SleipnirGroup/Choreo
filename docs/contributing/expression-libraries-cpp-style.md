# Expression Libraries C++ Style Guide

This guide covers the C++ projects in `expression/`. These projects use
TrajoptLib's C++ naming and file
organization conventions. When a detail is not covered here, follow nearby
code and let `wpiformat` format the result.

## Project boundaries and file organization

- `expression/core/` contains Choreo's ChaiScript expression extensions. Put
  public headers in `expression/core/include/choreo/expression/`, implementations in
  `expression/core/src/choreo/expression/`, and tests in
  `expression/core/test/src/syntax/` or `expression/core/test/src/quantity/`.
- `expression/evaluation/` contains the WPILib-facing expression API. Put public
  headers in `expression/evaluation/include/choreo/expression/evaluation/`, private
  implementation files in the matching `src/expression/`, `src/geometry/`,
  or `src/quantity/` directory, and tests in
  `expression/evaluation/test/src/expression/`.
- `expression/wpilib-extras/` is a header-only WPILib extension library. Put public
  headers under `expression/wpilib-extras/include/wpi/`, grouped by API area,
  and tests in `expression/wpilib-extras/test/src/geometry/`.
- Keep public declarations in installed headers. Keep implementation details
  private to `src/` unless the API is naturally header-only or needs to be
  templated.
- Use lowercase snake_case for C++ source and header filenames. Use the
  library's public include paths, such as
  `<choreo/expression/evaluation/expression.hpp>`.
- Keep each library's CMake target and its dependencies scoped to that
  project. `expression/core/` and `expression/wpilib-extras/` use C++20;
  `expression/evaluation/`
  uses C++23. Follow the relevant target's existing compile-feature and
  dependency setup.

## Formatting and includes

- Start C++ source and header files with the existing copyright line:
  `// Copyright (c) Choreo contributors`.
- Use `#pragma once` in headers, two-space indentation, and braces around
  conditional and loop bodies, including single-statement bodies.
- Use LF line endings.
- In a `.cpp` file, include its corresponding header first when it has one,
  followed by standard-library headers, external headers, and project headers.
  Separate groups with blank lines. In headers, include only what the header
  needs and keep the same grouping.
- Prefer standard-library types that make ownership and failure behavior
  explicit, such as `std::string_view` and `std::span` for borrowed input,
  `std::move` for transfers, and `std::optional`, `std::variant`, or
  `std::expected` where appropriate.
- Run `pnpm run fmtCpp` from the repository root. This invokes the repository's
  `wpiformat` setup; do not manually tune whitespace or line wrapping around
  its output.

## Naming and API design

- Use `PascalCase` for types and `snake_case` for functions, methods, variables,
  and data fields, for example `SyntaxTree::parse`,
  `EvaluationContext::set_variables`, and `Polygon2d::nearest`.
- Preserve established WPILib spellings such as `Polygon2d` and `Pose2d`.
  Keep expression-language constructor and method spellings unchanged; those
  names are part of the expression language, not C++ identifiers.
- Prefix private data members with `m_`, as in `m_source` and `m_vertices`.
- Keep APIs within their existing namespaces: `choreo::expression`,
  `wpilib::expression`, or `wpi::math`, as appropriate.
- Prefer explicit types and errors that preserve useful context. Keep
  expression parsing, evaluation, and geometry-editing responsibilities in
  the module that owns them rather than adding unrelated public surface.

## Documentation and tests

- Add concise Doxygen documentation for public APIs and non-obvious behavior,
  using `///` comments. Describe units, error
  conditions, and ownership when they are part of the contract.
- These projects use small C++ test executables registered with CTest rather
  than Catch2. `expression/core/` and `expression/evaluation/` dispatch named
  test cases from their test executable; `expression/wpilib-extras/` has a
  focused test executable.
- Add behavior-focused test cases and register them with the relevant
  project's existing CMake setup. Keep failures visible with a nonzero exit
  status and a useful diagnostic.
- Test boundary and error behavior when it is part of the API, including
  malformed expressions, incompatible dimensions, invalid geometry, and
  rejected edits as relevant to the code being changed.
