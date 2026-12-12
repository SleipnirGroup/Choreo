# Application document layer

`choreo::document_app` combines the v4 persisted document models with immutable
snapshots, undo/redo, revision guards, evaluation, and atomic file persistence.
It links the current `choreo::expression_evaluation` library.

## Variables and config

`Document::variablesSource` is the authoritative standalone `.chex` text.
Snapshots, history, serialization, save results, and dirty tracking include this
text separately from the project and trajectory JSON.

Every commit re-evaluates declarations and active trajectory expressions.
Malformed drafts remain editable and savable, with explicit diagnostics.
Independent valid declarations remain available for analysis, but the published
expression context changes only when the entire variables document is valid.
Reload starts a new context rather than trusting persisted caches.

Choreo materializes the `config` namespace into evaluated SI values and derives
the drive type from exactly one wheel-kind namespace. Config dimensions,
physical values, and geometry are validated outside the generic expression
library. Valid variables are published even when config is invalid; the previous
config cache is retained, but generation and variable codegen are blocked.
Disabled constraints and markers do not block generation.
The declaration `config.motor.k_V` populates the cache's `motor.kV` field;
`kV` itself is reserved as the kilovolt unit.

`ResolveVariablesFile` checks the relative `.chex` path after symbolic-link
resolution. Missing variables files are reported, never silently recreated by
save or reload. Creating a new project must explicitly create its variables file.
Partial save failures are returned per file and remain dirty.

## Java code generation

Java rendering uses evaluated standalone declarations, not embedded project
variables. Invalid variables/config and unsupported codegen language selections
produce explicit errors. Existing generated-file ownership checks and atomic
writes are retained.

## Build and test

```sh
cmake -S cpp/choreo_app -B build/app
cmake --build build/app --config Release
ctest --test-dir build/app -C Release --output-on-failure
```

Native server composition additionally requires source-built WPILib networking;
select `CHOREO_WPILIB_SOURCE_BUILD=ON` before configuring expression dependencies.
