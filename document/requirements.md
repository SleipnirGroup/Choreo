# Project and Trajectory Requirements

These are requirements for the planned v4 document and application behavior,
not a claim that the current application implements them. The JSON schemas
describe persisted shapes; Choreo must enforce cross-file, expression, geometry,
and runtime rules that JSON Schema cannot express.

## Files and identity

- A project has a `.chor` file, a separate `.chex` (Choreo Expressions)
  variables declaration document, and `.traj` files. The variables file must
  use the `.chex` extension. There is no v3 upgrade support.
- The project stores a required path to the variables file relative to the
  project directory. Choreo must resolve it within that directory, including
  after path and symbolic-link resolution. The new-project default is
  `variables.chex`. A missing file is reported and blocks generation; it is not
  silently recreated.
- Distinct logical objects have UUIDs unique throughout the project, including
  trajectories, waypoints, constraints, and event markers. A snapshot of an
  object retains its UUID. Duplicating a trajectory creates new UUIDs for its
  objects and remaps internal references.
- Waypoint references use UUIDs or the `first` and `last` sentinels. An output
  snapshot resolves references against the waypoint order used for that output,
  not against a subsequently edited order.

## Variables and expressions

- The standalone text file is authoritative and is edited in a dedicated
  CodeMirror component. Saving malformed or invalid drafts is permitted.
  Parsing recovers individual malformed declarations where possible and
  reports diagnostics, so independent declarations can still be analyzed.
- Authoritative evaluation happens in C++. Declarations use `name = expression;`
  or `name: Type = expression;`, with namespaces and comments. Annotations
  validate the result; omitted types are inferred and shown as editor inlay
  hints for the currently published document. References use
  root-qualified paths and may refer only to earlier declarations; self- and
  forward references are invalid. Built-in identifiers are reserved at every
  namespace level.
- The expression service publishes a new context only when the entire
  expression document is valid; otherwise it retains its last published
  context in the current session. A syntactically and semantically valid
  expression document may still have an invalid Choreo config: publish its
  expression variables, report config errors, and block generation.
- Choreo-specific config validation and materialization belong in Choreo,
  outside the generic expression subproject. No last-valid variables-document
  snapshot is required for generation across restarts.
- Editable scalar and geometry fields store one complete expression as `exp`
  and its last valid evaluated value as `val`, or `null` if no valid value
  exists. Cached values can be stale. On opening and after relevant changes,
  re-evaluate rather than persisting freshness metadata. Expected expression
  types and geometry frames are field-level schema annotations:
  `x-choreo-expression-type` and `x-choreo-coordinate-frame`. These annotations
  do not replace runtime validation and are not stored in document values.
- A valid expression context, valid Choreo config, available selected field,
  and valid active trajectory inputs are required for trajectory generation.
  Disabled constraints and markers do not block generation. Variable codegen
  requires valid variables and config. A missing or invalid config blocks
  generation even if unrelated variables are available.

## Robot config

- The variables document must define the required `config` namespace and
  exactly one of `config.swerve`, `config.mecanum`, and
  `config.differential`. This drive-kind namespace is the source of
  truth for drive type. Extra declarations, including helpers inside `config`,
  are allowed. The config may depend on earlier variables, and later variables
  may refer to config declarations.
- The project stores a nullable last-valid config cache; a trajectory stores
  the evaluated config snapshot used for its output. These contain evaluated
  SI values, not expressions. Its single direct drive-kind object
  (`swerve`, `mecanum`, or `differential`) must match the derived `driveType`.
  Validate the source declaration paths, types, dimensions, and physical rules
  in Choreo code and documentation rather than coupling them to the expression
  engine.
- Required declarations are `config.mass` (`Mass`), `config.inertia` (`MoI`),
  `config.gearing` (`Number`), `config.radius` (`Length`), `config.cof`
  (`Number`), and `config.bumpers` (`Polygon`). `config.motor` contains
  `freeSpeed` (`AngVel`), `stallTorque` (`Torque`), `kT` (`KT`), `k_V` (`KV`),
  and `supplyLimit` and `statorLimit` (`Current`). Each evaluates to a
  strictly positive value. Differential `trackwidth` is a strictly positive
  `Length`.
- The `config.motor.k_V` declaration materializes into the cache's `motor.kV`
  field. The declaration cannot be named `kV`, which is a reserved kilovolt unit.
- Bumpers and wheel positions use the robot-local frame: +x forward and +y
  left. Bumpers are an implicitly closed, convex, nonzero-area polygon with at
  least three distinct vertices and either winding. Swerve `positions` is a
  polygon of at least three distinct wheel positions; preserve its vertex order
  without requiring convexity or a winding. Mecanum `positions` is a
  `Rectangle` whose four corners define the wheel positions, with strictly
  positive local x and y widths. Its evaluated cache stores a center pose,
  `xWidth`, and `yWidth`, not a vertex list.
- Support constructing a polygon from a rectangle. Its rectangle-local vertex
  order is (+x,+y), (+x,-y), (-x,-y), (-x,+y). Geometry editing should retain
  the rectangle representation and its handles via `Polygon(Rectangle(...))`.
- New projects receive a complete config template. A manual drive-kind change
  is allowed; an undoable drive-switch action should preserve the previous
  block as commented text.

## Fields and coordinate frames

- Each project requires a nonempty symbolic field identifier, resolved against
  Choreo's field catalog. WPILib entries use symbolic `FieldId` names, not enum
  ordinals; Choreo maintains the mapping and also offers separately identified
  native SVG fields. Runtime catalog resolution, not the schema, validates
  identifiers. An unavailable field is reported and blocks generation.
- Show available entries with filters for FRC/FTC program, season, and source.
  Entries without an image are hidden; selectable entries require positive
  field dimensions. Prefer Choreo's current-season SVG field for new projects
  when available. A Choreo SVG entry may explicitly reuse a WPILib entry's
  dimensions and AprilTag metadata.
- Field-relative poses use a right-handed frame centered on the field floor:
  +x points toward the blue wall, +y points left when facing +x, heading zero
  points along +x, and positive heading is counter-clockwise. Robot-relative
  geometry remains in the robot frame. Waypoints outside the field are
  permitted.
- The robot application supplies whether to mirror or rotate for the opposite
  alliance; it does not need a field ID from the trajectory. The app's preview
  transform is chosen manually and stored as a local UI preference. The default
  alliance is deferred.
- Offer users editable declaration blocks for field length and width and 2D
  AprilTag poses, under the `field` namespace. Offer the blocks during project
  creation and allow insertion later at the top of the variables document.
  Report name conflicts without overwriting existing declarations. On a field
  change, leave inserted constants unchanged and warn that they may describe
  the prior field; no provenance is persisted, so the warning is made at the
  change. Only offer tag constants when tag metadata is available.
- Update WPILib to an unreleased center-frame commit and build it from source.
  Upstream commit `afecc119428dd5a290ce9829b8d272c4c3d43790` was verified to
  contain the center-frame convention; this dependency update is not yet
  implemented.

## Trajectories and waypoints

- A saved draft may have fewer than two waypoints, but generation requires at
  least two. A waypoint stores one `Pose` expression; use the expression
  library's pose handles for editing. A bare shared-pose reference is currently
  locked; supported literal offsets can be edited without modifying the
  shared variable.
- `fixTranslation` and `fixHeading` are independent. Unfixed components supply
  optimizer starting guesses. Headings represent orientation, not a turn
  count; the optimizer may choose either rotation direction. Intentional full
  turns require other constraints or waypoints.
- A split partitions output and does not imply a stop. Split flags on the
  first and last waypoints are ignored. A `StopPoint` is a separate
  constraint.
- A waypoint's saved `intervals` is its manual count. A manual override on an
  outgoing segment requires at least one interval; when disabled, preserve the
  manual count. The last waypoint's interval settings are preserved but
  ignored. Automatic selection uses a positive `targetDt` time expression.
  Store the count actually used for each generated segment in
  `output.intervals`, in snapshot waypoint order, with exactly one positive
  count per adjacent waypoint pair.
- Store waypoint timestamps in `output.waypoints` in the same order as the
  generation snapshot. Choreo must verify the snapshot, timestamps, and
  interval counts correspond. Output uses `Holonomic` samples for swerve and
  mecanum, or `Differential` samples for differential drive.
- Keep the generation snapshot's expression text and evaluated values. The
  application validates that successful snapshots have non-null values.
  Determine output freshness by comparing effective generation inputs, not
  expression spelling. Equivalent edits such as `1 m` to `100 cm` remain
  current; a field selection change alone does not make output stale.
- Keep previously generated output when inputs become invalid or stale. It may
  still be viewed and used, with its stale or unknown status clearly indicated.
- `PointAt` uses one field-frame `Translation` expression for its target.
  Its required `heading` is a robot-local `Rotation` expression, cached as a
  `Rotation2d`, replacing `flip`. The robot orientation plus this local angle
  must point toward the target within the angular tolerance: zero aims the
  front (+x), pi radians aims the rear, and pi/2 radians aims the left (+y).
  `KeepInCircle`, `KeepInRectangle`, `KeepInLane`, and `KeepOutCircle` are not
  v4 constraints. More flexible geometry and bumper-versus-center constraints
  are future work. Normalize reversed constraint endpoints into waypoint order.
- Preserve legacy waypoint-deletion behavior for constraints: remove point
  constraints attached to the deleted waypoint; move range endpoints inward,
  removing ranges that cannot apply; leave already-unresolved constraints for
  retargeting. An enabled unresolved constraint blocks generation.

## Event markers

- Markers have a UUID, trimmed nonempty case-sensitive name, required
  `enabled` flag, waypoint anchor, cached nullable `targetTime`, and a time
  expression offset. Names need not be unique. Markers do not contain command
  trees or named-command payloads.
- A marker's time is its cached anchor time plus its evaluated offset. A valid
  name or offset edit updates event data without regenerating the trajectory.
  If the current anchor is deleted, retain its UUID and show it as unresolved;
  retain its cached time for the old output. If generation later replaces the
  output while a disabled marker cannot be resolved, clear its old cached time.
- Disabled markers neither trigger nor block generation. When an enabled
  marker's offset is invalid, playback of retained output uses its last-valid
  offset with a warning, or skips the marker with a warning if none exists.
- Resolved times outside the trajectory are retained, but normal playback skips
  markers before the start and after the end. Ordering of simultaneous markers
  is unspecified. Assign events to splits by resolved event time; a marker
  exactly on a boundary belongs to both adjacent splits, matching legacy
  behavior.

## Code generation

- Codegen is optional (`codegen: null`). A configured project selects exactly
  one of Java, C++, or Python, a nonempty output root relative to the project,
  and explicit switches for variables and trajectory metadata. The optional
  ChoreoLib helper switch defaults to disabled. The output root may be outside
  the project directory; Choreo validates that it is relative.
  Infer Java packages from path components after a `java` directory and C++
  namespaces from components after an `include` directory. Allow an explicit
  package or namespace override when inference is unavailable.
- Generate all supported declarations, including namespaces and `config`,
  as evaluated-value snapshots. Preserve namespace nesting using C++
  namespaces, Java nested types, and a single-file Python representation.
  Use unit-aware target types where available; otherwise emit SI numeric values
  with a warning. Represent polygons as lists of vertices in every language.
  Sanitize invalid target-language identifiers and report collisions as
  errors.
- Generate variables and trajectory metadata in separate files. Trajectory
  metadata includes trajectory names, split identifiers, duration, and start
  and end poses, but not sample arrays or event metadata. Omit trajectories
  with no output and warn; include stale saved output with a warning.
- Regenerate automatically from successfully saved relevant inputs and saved
  trajectory outputs. Block variable codegen for invalid variables or config.
  Pause automatic codegen when relevant autosaves fail; keep previous generated
  files and report their stale state.

## Autosave and concurrent changes

- Autosave coordinated sets of related project, variables, and trajectory
  changes. An unsaved edit indicates a save failure, not a normal editing mode.
  Keep the editor usable, report failures prominently, and retry. Crash recovery
  for partially completed multi-file saves is deferred.
- Generation may run transiently from valid in-memory inputs while saving
  fails. Do not persist or code-generate its output until relevant saves
  succeed. Discard a result if effective generation inputs changed while it
  was running or awaiting save; equivalent expression edits with equal
  effective inputs do not invalidate it.
- Reload non-conflicting external file changes automatically. Attempt a
  three-way merge when local edits exist: use UUID-aware structural merges for
  JSON and text merges for the variables document. Pause the related save set
  and require resolution for conflicting edits or waypoint order changes;
  unrelated save sets may continue.
- Do not open the same project in multiple Choreo instances simultaneously.
  Choreo does not enforce this or provide an in-app warning.
- Undo history is session-only. Deleting a trajectory moves its file to the
  operating system's trash when available; if that fails, leave the file in
  place and report the failure instead of permanently deleting it.

## Deferred decisions

- Default alliance, custom-field support, field-catalog versioning, and
  collision handling between WPILib and Choreo field identifiers.
- Crash recovery for interrupted coordinated saves and the design of future
  flexible field-geometry constraints.

## Schema tests

With the existing `jsonschema` and `referencing` Python dependencies available,
run `python -m unittest discover -s document\tests`. These tests check schema
shapes and references; they do not implement or test the runtime requirements
above.

The TypeScript document types are generated from the document schemas. After
changing a schema, run
`pnpm --filter @choreo/document generate` and commit the generated files.
Run `pnpm --filter @choreo/document check-generated` and
`pnpm --filter @choreo/document typecheck` to verify them. Update the schema
version constants when the corresponding schema versions change. TypeScript
cannot enforce every schema constraint, so runtime validation remains required.
