# C++ Document Core

The robot-facing document package depends on WPILib and
`expression/wpilib-extras`, not on Immer, LLNL units or expression evaluation.
The v4 JSON schemas and [requirements](../requirements.md) are authoritative;
these types do not implement application-side evaluation, autosave or codegen.

- Projects reference a separate `.chex` variables document and store a nullable
  last-valid evaluated config cache.
- Evaluated configs store the selected drive-kind object directly alongside
  the other config properties.
- Editable scalar and geometry fields retain expression text and a nullable
  last-valid value. Null values allow invalid drafts to round-trip.
- Config caches contain evaluated SI values. Swerve positions are an ordered
  polygon; mecanum positions retain their rectangle representation. Bumpers
  must be convex with nonzero area, with either winding.
- Physical config values and cached timestamps use WPILib units in C++; their
  JSON representation remains numeric SI values. Gearing and friction
  coefficient are dimensionless.
- `PointAt` uses a field-frame translation and a robot-local rotation.
- Constraint types are in `choreo::document::constraints`, with headers under
  `choreo/document/constraints/`.
- Outputs use `Holonomic` or `Differential` samples and one positive interval
  count per snapshot segment. Markers have an `enabled` flag, not command trees.
- Readers reject other schema versions; there is no v3 migration.
- The code-generation language enum is generated from `project.schema.json`.
  Regenerate it with `pnpm --filter @choreo/document generate` after changes.

With a supported C++23 compiler and Python's `jsonschema` and `referencing`
packages:

```powershell
cmake -S document\cpp -B build\document
cmake --build build\document --config Release --parallel 3
ctest --test-dir build\document -C Release --output-on-failure
```

The shared test emits project and trajectory fixtures. The schema test validates
the emitted JSON against the same schemas as the application. Output samples
are normalized to start at zero; sorting that changes split membership or
split-boundary identity is rejected.

## Schema Change Notes

Keep serializers and public types consistent with the schemas, including
required nullable fields versus optional fields. Preserve the distinction
between editable expressions and frozen generation config/snapshots. Add
round-trip and invalid-input tests to the existing shared test, validate emitted
fixtures, and keep application-only behavior outside this shared target.

Install component `choreo-document-core` for consumers, along with WPILib and
`wpilib-extras`. The installed-consumer fixture checks exported target wiring.
