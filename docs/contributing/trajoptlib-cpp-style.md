# TrajoptLib C++ Style Guide

This guide captures the C++ formatting, organization, and documentation
conventions used in `trajoptlib`. Follow nearby code when a detail is not covered
here, and use `wpiformat` as the final authority for formatting.

## File organization

- Put public headers under `trajoptlib/include/trajopt/`. Group related APIs in
  the existing `constraint/`, `geometry/`, `path/`, `spline/`, or `util/`
  directories; drivetrain-specific public APIs live at the `trajopt/` level.
- Put non-template implementations under `trajoptlib/src/`, following the
  public header's domain. Keep templates and small inline definitions in their
  headers.
- Put C++ tests under `trajoptlib/test/src/`, grouped by the feature area they
  exercise. Use the existing `test/src` layout as a guide.
- Keep examples separate from the library and tests.

## Formatting and includes

- Start C++ source and header files with the copyright line used by the
  neighboring files: `// Copyright (c) TrajoptLib contributors`.
- Use `#pragma once` in headers, two-space indentation, and braces around
  conditional and loop bodies, including single-statement bodies.
- Use LF line endings.
- In a `.cpp` file, include its corresponding public header first. Follow it
  with standard-library headers, external-library headers, then project
  headers, separated into groups by blank lines. In a header, include only what
  the header needs and keep the same grouping.
- Prefer standard-library facilities already used by the library, such as
  `std::span` for non-owning ranges, `std::move` when taking ownership, and
  `std::expected` for operations that can return a failure value.
- Let `wpiformat` apply whitespace and line wrapping instead of hand-tuning
  formatting. From the repository root, run `pnpm run fmtCpp`. CI also runs
  `wpiformat`'s clang-tidy checks for TrajoptLib.

## Naming and API documentation

- Use `PascalCase` for types and `snake_case` for functions, methods, variables,
  and member fields. Use uppercase names for macros.
- Prefer descriptive names that communicate the value or unit. When a
  mathematical model needs compact notation, explain the notation near its
  use, as the trajectory generator does for its physics symbols.
- Document public classes, functions, and non-obvious fields with `///`
  comments. Describe behavior and units; use `@param` and `@return` where they
  clarify the contract.
- Keep comments focused on intent, assumptions, units, or non-obvious
  decisions. Do not narrate straightforward code.
- Use `namespace trajopt` for library APIs and keep implementation details out
  of the public interface where practical.

## Tests and build organization

- Use Catch2 `TEST_CASE` tests. Name cases to identify the feature and behavior,
  and use tags consistent with the feature being tested.
- Keep tests focused on observable behavior. Use `CHECK` for ordinary
  assertions and Catch2 matchers such as `WithinAbs` when floating-point
  comparisons need a tolerance. Use `static_assert` for compile-time
  properties.
- Add new test sources to the existing test tree and reuse the CMake
  `trajopt_add_test` helper rather than creating a separate test setup.
- Reuse the `compiler_flags` helper for CMake targets so warning and language
  settings stay consistent.
