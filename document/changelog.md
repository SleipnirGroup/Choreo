# v4 document format

These schemas describe the planned v4 format. They do not imply that current
application readers, writers, or runtime validation already implement it.
There is no v3 upgrade support. See [requirements.md](requirements.md) for
behavior, validation rules, and deferred decisions.

## General

- Persisted field names use mixedCase.
- Projects, trajectories, waypoints, constraints, and event markers use
  canonical 8-4-4-4-12 UUID strings. Waypoint references are `"first"`,
  `"last"`, or `{"uuid": "<waypoint UUID>"}`.
- Current trajectory parameters and generation snapshots preserve expression
  text and cached values. Project config caches and generated config snapshots
  contain evaluated SI values.
- `x-choreo-expression-type` on an expression field declares the expected
  expression-engine type. `x-choreo-coordinate-frame` declares `"field"` or
  `"robot"` on a field containing frame-dependent geometry. They are schema
  annotations for developer context, not persisted properties or substitutes for validation.

## Expressions and geometry

Scalar and whole-geometry expressions contain required `exp` and `val`
properties. The cached `val` can be `null` if evaluation has never succeeded,
or can be an older valid value when the current expression is invalid:

```json
{ "exp": "2 m", "val": 2.0 }
```

```json
{
  "exp": "Pose(2 m, 1 m, 90 deg)",
  "val": {
    "translation": { "x": 2.0, "y": 1.0 },
    "rotation": { "radians": 1.5707963267948966 }
  }
}
```

The expression applies to the complete geometry value, not separate
coordinate expressions. Re-evaluation establishes whether the cache is
current. The unused ambiguous `GeometryExpr` union is removed.

## Project

- A `.chor` requires `version: 4`, a symbolic `fieldId`, and a `variablesFile`
  path relative to and contained in its project directory. Choreo resolves field
  availability and validates path containment.
- Variables files use the `.chex` extension, meaning **Choreo Expressions**.
  The default filename is `variables.chex`.
- The standalone variables file is authoritative for declarations and
  `config`; the project's nullable `config` is only a last-valid cache. Exactly
  one direct drive-kind namespace (`config.swerve`, `config.mecanum`, or
  `config.differential`) determines cached `driveType`. Evaluated configs store
  that drive-kind object directly alongside the other config properties.
  Swerve wheel positions and bumpers are polygons; mecanum wheel positions are
  a rectangle with a center pose and positive `xWidth` and `yWidth`;
  differential uses `trackwidth`. The schemas check basic counts, uniqueness,
  positivity, and consistency; Choreo validates remaining geometric and
  expression rules.
- `codegen` is `null` when disabled. Otherwise it specifies an output `root`,
  one `language` (`Java`, `C++`, or `Python`), the `genVars`, `genTrajData`,
  and optional `useChoreoLib` switches, and optionally a package/namespace
  override. The output path may be outside the project directory.
- The unused `generationFeatures` list is removed.

## Trajectory

- Saved drafts may have fewer than two waypoints. Generation requires at
  least two. Waypoints store a whole `Pose` expression and independently
  specify fixed translation and heading.
- Split flags do not imply stops. Waypoints retain their manual interval count
  even when automatic interval selection is enabled.
- The nullable generated `output` contains `sampleType`, waypoint timestamps,
  actual segment interval counts, split indices, and a WPILib trajectory.
  `Holonomic` is used for swerve and mecanum; `Differential` is used for
  differential drive. `sampleType` must match the sample shape.
- Samples use WPILib's `HolonomicSample` or `DifferentialSample` serialization.
  Sample forces are not stored; differential samples also include left and
  right velocity. Progress updates are described below.
- Invalid or stale inputs do not erase old generated output; the application
  determines freshness from effective generation inputs.

### Constraints

Constraint data stores properties alongside the `type` tag. The supported
variants are `StopPoint`, `PointAt`, `MaxLinearVelocity`,
`MaxLinearAcceleration`, `MaxAngularVelocity`, and `Heading`.
`PointAt.target` is one field-frame `Translation` expression. `PointAt.heading`
replaces `flip` with a robot-local `Rotation` expression cached as a
`Rotation2d`: zero aims the front at the target, pi radians aims the rear,
and pi/2 radians aims the left side. The circle constraint and other legacy
field-geometry constraints are removed.

### Event markers

Markers have a trimmed nonempty name, required `enabled`, waypoint `target`,
nullable cached `targetTime`, and offset expression. Command payloads and
command trees are removed. A marker with an unresolved anchor remains in the
document for repair.

## Progress messages

The v4 document schemas also define versioned JSON progress messages:

- `incompleteTrajectory`: a base64-encoded WPILib struct-array sample update,
  with drive type, sample count, struct type, and struct size.
- `diagnostic`: diagnostic text in `payload.text`.
- `error`: an error message in `payload.message`.
- `completeTrajectory`: the generated trajectory file JSON string in
  `payload.trajectoryFile`.

All progress messages have `version: 1` and an `event` discriminator.
