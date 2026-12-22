# Application document layer

`choreo::document_app` combines the v4 persisted document models with immutable
snapshots, undo/redo, revision guards, evaluation, and atomic file persistence.
It links the current `choreo::expression_evaluation` library.

## Variables and config

`Document::variablesSource` is the authoritative standalone `.chex` text.
Snapshots, history, serialization, save results, and dirty tracking include this
text separately from the project and trajectory JSON.

Commits reuse valid declarations, config, and unchanged trajectory evaluations
when the variables source is unchanged. For edits confined to existing
variable initializers, unaffected declaration values, config, and trajectories
are reused, including transitive dependency tracking. Structural changes and
invalid variables/config take conservative evaluation paths. All commits
enforce valid, unique document identities.
Identity indexes are shared across snapshots and updated for changed
trajectories, and diagnostics are indexed by trajectory when reusing
evaluations. For changed trajectories with an unchanged context, successfully
evaluated expressions are reused individually when their source is unchanged;
invalid expressions are reevaluated.
Malformed drafts remain editable and savable, with explicit diagnostics.
Independent valid declarations remain available for analysis, but the published
expression context changes only when the entire variables document is valid.
Reload starts a new context rather than trusting persisted caches.

History stores reversible trajectory changes instead of retaining every full
snapshot. Variable-only edits retain evaluated trajectory values separately
from their unchanged structure; other edits store changed waypoints separately
and reuse identical generated outputs. Identity indexes are also shared when
trajectory identities do not change. Undo and redo restore cached values and
diagnostics without reevaluating them. This does not change saved file formats.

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
`SaveFiles` reuses serialized unchanged trajectories from its previous snapshot
and skips writing regular single-link files whose current bytes already match.
It still replaces externally modified files, symlinks, and hard links. Skipped
writes cannot report replacement-permission errors, and saves do not lock out
concurrent external edits.
`IsTrajectoryDirty` compares the trajectory's evaluated parameters directly
with its generation snapshot. It ignores expression spelling, disabled
constraints, and inactive split and interval settings. A missing snapshot,
unavailable active value, or unresolved active constraint is dirty; an unknown
trajectory ID is an error. `IsTrajectoryConfigDirty` separately compares the
current evaluated robot config with the trajectory's generation config. It
reports dirty if either config is missing or the current variables or config are
invalid, even when a previous valid config remains cached.
`AreTrajectoryGenerationInputsDirty` combines both checks with generation
validity, including diagnostics on expressions with stale cached values. It
can signal that regeneration is needed, while `CanGenerate` indicates whether
current inputs permit it. These checks do not establish full output freshness
or validate event timing.

Saved-file tracking is separate: use `IsTrajectoryFileDirty` for trajectory
files and `IsProjectDirty` and `IsVariablesDirty` for their respective files.
File dirty checks cache results and successfully parsed saved JSON. They still
compare the complete saved JSON, including unknown properties, and report
malformed saved data.

## Code generation

Code generation uses evaluated standalone declarations, not embedded project
variables. Invalid variables/config and unsupported codegen language selections
produce explicit errors.

The application-facing `codegen::WriteFiles` entry point checks the snapshot
and supplies typed project, evaluated variables, and trajectories to the
separate `choreo::codegen` library in `cpp/choreo_codegen`. That library
provides language-specific renderers, dispatch, and file policies.
`choreo::utils` in `cpp/choreo_utils` provides atomic file writing for both.
`CodeGenerator` provides the shared typed rendering and file-writing interface;
`GetCodeGenerator` selects the Java, C++, or Python implementation.
For language switching and cross-language cleanup, use `codegen::WriteFiles`.
The installed `choreo-document-app` package requires the separately installed
`choreo-codegen` and `choreo-utils` packages. Codegen also depends on the
document-core and expression-evaluation libraries for its typed inputs, but not
on the application document library. Its renderers currently convert those
inputs to JSON internally; the JSON renderer overloads are also still available.
File generation uses the project's typed `CodeGenConfig`; JSON file-writing
overloads adapt their settings once and retain their existing defaults.
`EvaluatedDocument` is a non-owning view: the project, variable storage, and
pointed-to trajectories must remain alive throughout each codegen call.

All variable types, including poses, are generated directly in their declared
namespace.

Codegen inputs have a stable ordering: variables by namespace, name, and ID;
trajectories by name and UUID. The codegen library orders the supplied snapshot
without relying on container iteration order.

## Build and test

```sh
cmake -S cpp/choreo_app -B build/app
cmake --build build/app --config Release
ctest --test-dir build/app -C Release --output-on-failure
```

For a local 101-trajectory commit benchmark, run
`build/app/Release/choreo_document_app_test --benchmark` (adjust the executable
path for the build generator). For the save benchmark, run
`build/app/Release/choreo_document_save_test build/app --benchmark`.

Native server composition additionally requires source-built WPILib networking;
select `CHOREO_WPILIB_SOURCE_BUILD=ON` before configuring expression dependencies.
