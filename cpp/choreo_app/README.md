# Application document layer

`choreo::document_app` combines the v4 document models with immutable
snapshots, evaluation, undo/redo, revision guards, and persistence with atomic
file replacement. It links `choreo::expression_evaluation`.

This document layer manages the editable inputs and accepted results; it is
not itself the trajectory generator.

## Application coordinator

`application::DocumentCoordinator` composes the existing document session and
persistence state behind an `application::SequentialExecutor` supplied by the
application runtime. The document name is an alias for the shared
`choreo::util::SequentialExecutor` contract.
Coordinator methods are synchronous and must be called in the executor's
context; calling them elsewhere throws `std::logic_error`. This is the
application's event-loop thread. Code running on other threads posts work to
the executor.
Its `Post` method must be thread-safe, queue tasks without running them inline,
and execute them sequentially in submission order. The executor must outlive
the coordinator. Accepted asynchronous work reserves its completion before
starting; committing a reservation is allocation-free and ordered with ordinary
posts. The executor must remain alive and accepting until reservations drain.
The WPILib executor rejects shutdown while a reservation remains outstanding.

`GetView` returns the immutable snapshot, its matching revision, undo/redo
availability, a project token, and file dirty state as one value. Ordinary
edits must include the revision they were based on; stale edits return a
structured `stale_revision` error. Generated trajectories must include the
project token captured when generation started. `CommitGeneratedTrajectory`
returns a view after validating the result against current effective inputs.
Valid results are accepted immediately, even when input files are unsaved or
their saves fail.
Ordinary coordinator commits cannot change generated config, snapshot, or
output; submit those through the generated-result operation instead.

Document subscriptions return an initial view and then ordered publication
events with a document-event sequence. Service statuses use a separate
subscription and sequence so progress and save outcomes do not advance the
document revision. A status snapshot contains the latest status per service and
operation ID; statuses are retained for the project lifetime so a result cannot
be evicted before its acknowledgement is received. Memory use therefore grows
with the number of distinct operations. Optional progress is normalized to
`[0, 1]`. Status updates must include the project token they belong to.
Treat notifications as hints and call `GetStatusSnapshot()` to resynchronize.
A newly registered listener may receive an already-queued, older notification;
the snapshot remains authoritative.
`OpenProject`, `OpenInMemoryProject`, `ReplaceProject`, and `CloseProject`
advance the token and clear statuses, invalidating pending work from the previous project. Opening and
replacement accept already prepared document content and its serialized saved
baseline; filesystem reads and parsing remain the caller's responsibility.
`OpenProject` requires that no project is open, `ReplaceProject` requires an
open project, and `CloseProject` makes document operations return
`project_closed`.
Subscribers receive an explicit status reset for the new token. Store callbacks
only enqueue notifications; listeners run later in the executor context and
should remain short.

Application-owned filesystem work uses shared lifecycle coordination. Ordinary
autosaves and pending deletions can run independently through logical-file
actors. Structural workspace intents are ordered separately from file work:
they wait for earlier work on affected trajectories, while unrelated files can
proceed. Lifecycle barriers drain earlier admitted file work.
At most 1,024 structural intents and independent file operations may be
outstanding; further admissions fail explicitly. Lifecycle transitions and
internal drain barriers remain available. A multi-file operation submits at
most 1,024 of its file requests to actors at a time.
Operations revalidate their project and bindings, perform preparation on a
worker, and apply outcomes in the executor context. Project lifetime changes and coordinator shutdown
reject outstanding work. File-binding changes are published separately and
existing file paths cannot be rebound in the same project lifetime. The queue
and executor must outlive the coordinator and services attached to them.

Shutdown stops accepting work, invalidates the project token, removes
subscriptions, and suppresses queued late notifications. Dependent workers and
child processes must be stopped or cancelled before the task executor and event
loop are torn down. The coordinator does not enqueue every document operation
or move commit work outside the executor context.

This coordinator does not resolve project paths or perform filesystem reads,
save scheduling, generation jobs, or HTTP/WebSocket handling; adjacent services
build on these contracts.

## Application runtime

When `wpinet` is available, `choreo::application_runtime` provides the
application composition root. `ApplicationRuntime` owns one WPILib
`EventLoopRunner`, injects it into `ApiServer`, and supplies a sequential task
executor to the coordinator, workspace service, and persistence service.
The separately built `choreo::wpilib_executor` target supplies
`choreo::wpi_async::LoopExecutor`; the server and document services share its
WPILib loop. Reusable worker and coroutine utilities live in `choreo::async`,
separate from the atomic-file utilities in `choreo::utils`.
The runtime owns a filesystem queue, its worker pool, and its file actors, shared by workspace and
persistence. Workspace file bindings are
published through the coordinator; the persistence service subscribes rather
than being called directly by the workspace service.

Register server routes through `Server()` before calling `Start()`. Route and
WebSocket callbacks already run on the runtime loop and can call `Documents()`
synchronously. Other threads should post work through `Executor()`. Posted
tasks are always deferred, including posts made from the loop itself. The
runtime reports task exceptions through its optional error handler (stderr by
default). Use `Server()` to configure routes and send messages; start and stop
the server through the runtime so its lifecycle stays coordinated.

`Operations()` provides bounded, service-owned coroutine work independent of an
HTTP connection. Call `Start()` on the executor with owned task inputs and the
captured project token; it returns an operation ID only after admission, or a
structured stopped, overload, invalid-operation, or status error. Accepted
tasks continue after disconnect. The work factory receives the operation ID
before execution so it can publish progress with the captured project token.
Completion publishes success, failure, or
`ServiceOperationCancelled` to the coordinator's status stream. Infrastructure
errors that prevent status publication reach the runtime error handler. Work
must revalidate its captured project token and must not retain request-owned
references. A status may become terminal before the acknowledgement arrives:
clients subscribe and use the sequenced snapshot to resynchronize. Snapshots
are bounded and are not durable across restart.

Call runtime `Start()` and `Stop()` from outside the event loop. An in-memory project must first be
saved, closed with explicit discard, or discarded using `Stop(true)`; otherwise
shutdown is rejected without stopping the runtime. It stops API ingress, drains
accepted service-owned operations while document services are still available,
shuts down the workspace for new requests, waits for accepted workspace work,
quiesces document changes, and flushes the latest bound snapshot before
stopping the worker, coordinator, and event loop. `Stop(true)` still attempts
to flush a disk-backed project. Stop other application task producers first.
After a failed flush is reported, correct the problem and call `Stop()` again,
or call `Stop(true)` to explicitly discard remaining unsaved work if the retry
also fails. The runtime cannot be restarted after stopping begins.
The application must negotiate and successfully complete `Stop()` before
destroying the runtime, off the event loop. A destructor cannot reject
destruction or preserve an unsaved in-memory project. If shutdown was not
completed, destructor cleanup attempts it and reports a failure to stderr and
the configured error handler; unsaved work is then lost. The handler may run on
the destroying thread as well as the event loop and must tolerate concurrent
calls.

## Concepts and terminology

- **Document content:** The editable project, trajectories, and `.chex`
  variables source, together with accepted generation results. Object
  identities are UUIDs used to track the project, trajectories, waypoints,
  constraints, and events. Duplicate identities and trajectory map keys
  that disagree with their trajectory UUIDs are rejected.
- **.chex file:** The text file containing project-wide variable definitions
  and robot config, written in the Choreo expression language.
- **Trajectory:** A planned robot motion, described by editable inputs and,
  after generation, timed motion output.
  - A **waypoint** specifies a position and orientation that guide the motion,
    with settings controlling which aspects are constrained to be exactly
    equal to the waypoint's values.
  - A **constraint** specifies additional conditions on the motion.
  - An **event** identifies a point for an action or other robot-side
    behavior. It references a waypoint and has a time-offset expression;
    the cached time at the anchor can be absent, for example before
    generation. When available, the event time is the anchor time plus the
    evaluated offset.
- **Document snapshot:** An immutable, point-in-time document containing
  both content and its evaluation state. A reader can keep an old snapshot
  while the session publishes another.
- **Evaluation projection:** The evaluation state associated with a
  document snapshot, including cached values, config, context, validity, and
  diagnostics. It is called a projection because it provides a derived view
  for application components, not a second independently edited document.
  Previous last-valid values may be retained when current expressions are
  invalid; check validity and diagnostics too.
- **Generation snapshot:** The frozen trajectory parameters used for an
  accepted generated result. It is distinct from a document snapshot and its
  evaluation projection; the associated robot config and output are also
  retained with the trajectory.
- **Materialize:** Combine content with the evaluation projection to produce
  a v4 model containing cached values used for persistence and generation.
- **Session:** The in-memory owner of the current document snapshot, its
  revision, and undo/redo history. A **commit** proposes replacement content;
  it is neither a Git commit nor a file save. The session validates and
  evaluates the proposal. If it has changed, it records history and
  **publishes** the new snapshot by making it current and notifying
  subscribers. A no-op is not published.
- **Revision:** A session-local counter for publications, not a file version.
  An expected-revision check rejects a stale ordinary commit; generation
  results use the input comparison described below instead. Not every edit is
  guarded. Callers must also ensure session mutations do not overlap other
  access, including reads.
- **Evaluation and diagnostics:** Evaluation resolves string expressions
  to dimensioned or geometry values. A diagnostic describes a problem associated with a
  document object and field. Full evaluation starts with a fresh context or a
  context supplied in a `Document`. Incremental evaluation can reuse the
  previous state and last-valid values; it does not guarantee that only the
  minimum necessary expressions are recalculated.
- **History and structural sharing:** Undo and redo restore prior document
  and evaluation states in memory, not files on disk. Immutable states can
  share unchanged data rather than copying it; "persistent" data structures
  describe this in-memory behavior, not disk persistence.
- **Saved-file baseline:** The content persistence tracks as saved for a
  file. **File dirty** compares a snapshot to that baseline, not to a fresh
  disk read, so it does not detect external edits by itself. A save replaces
  individual files atomically, not the entire project as one transaction;
  failures are reported per file and the failed files remain dirty.
- **Workspace and reload:** The workspace coordinates the session with
  saved-file state; it is not just a directory. Workspace reload accepts
  serialized content, while reload-files reads it from disk. Both prepare a
  replacement, reset saved baselines, and publish it. Session reload can also
  operate without changing baselines. A prepared reload evaluates the
  replacement before publication and rejects stale application. Applying a
  reload replaces session state and resets history rather than adding an undo
  step.
- **Effective parameters and generation checks:** The parameter comparison
  considers generation-relevant trajectory parameters, including evaluated
  waypoints and enabled constraints, while ignoring expression string content,
  disabled constraints, and inactive settings, such as the interval setting on
  the last waypoint, which has no outgoing segment. Parameter dirty compares
  these with the generation snapshot; it is separate from file dirty and
  robot-config comparison. A matching last-valid cache can make parameters
  appear clean even when the current expression is invalid. Generation
  eligibility also checks validity. Neither check proves that all output is
  fresh or that event timing is valid.
- **Code generation versus trajectory generation:** Code generation writes
  programming-language source for a robot project, including variables and
  trajectory metadata. Choreo can invoke it automatically when saving,
  but this document layer's save and code-generation calls are separate.
  Trajectory generation produces timed motion output and is a separate action.
- **Native server composition:** Connecting application functionality to the
  native HTTP/WebSocket server requires WPILib networking in addition to the
  document library. The document API integration is not currently present in
  this source tree; the generic server is separate from the document layer.

## Components and data flow

Components live under `choreo::document`, with implementation files in
matching `src` directories:

- **Document:** Holds authored content and its evaluation projection.
- **Session:** Publishes snapshots and revisions; it is the only component that
  commits or restores a snapshot.
- **Evaluation:** Produces a new candidate from document content and prior
  evaluation state.
- **History:** Records transitions and restores document/evaluation pairs.
- **Persistence:** Serializes snapshots and manages saved-file baselines.
- **Workspace:** Coordinates operations involving session and persistence.
- **Queries:** Computes read-only results from snapshots.
- **Codegen:** Renders and writes files from snapshots.

Persistence, queries, and codegen consume snapshots without publishing changes.

## Typical workflow

1. Load a project and its variables and trajectory files into a session and
   establish saved-file baselines.
2. Edit the content from a snapshot and commit it, using its revision to guard
   against overwriting a newer edit. Inspect diagnostics; invalid drafts can
   still be saved.
3. When inputs satisfy the requirements for generation, pass the evaluated
   inputs to an external trajectory generator. The session compares the
   returned result's inputs with the current inputs before accepting it.
4. Save the desired snapshot and inspect per-file errors. Saving is independent
   of generation: an edit can be saved before generating, and an accepted
   result must be saved separately to persist it.
5. If the application enables robot source-code generation, invoke that
   separately; `SaveFiles` does not call it.

For example:

1. A user views revision 12 of the whole workspace, edits a waypoint pose
   expression in one trajectory and commits it against revision 12. The
   session evaluates the edit, publishes revision 13, and reports diagnostics.
2. With valid inputs, the application starts generation from revision 13.
   While it runs, an edit to another trajectory publishes revision 14.
3. The application submits the result without a revision. The session accepts
   it if the generated trajectory's effective parameters and robot config
   still match, preserving the other edit. If those inputs instead changed,
   the application must generate again from the current state.
4. If the accepted result changes the document, the session publishes a new
   snapshot as revision 15. Saving it writes the accepted result; until then the change is
   only in memory. A save can also happen earlier, without generating.

## Document and snapshots

- A `.chor` project file contains project settings and a relative path to its
  `.chex` variables file. Each `.traj` file contains a trajectory's editable
  parameters and may also contain its accepted generation result.
- `DocumentContent` contains the authored project, trajectories, variables
  source, and accepted generation config, snapshots, and output.
- Editing current trajectory parameters does not automatically regenerate or
  discard an accepted result.
- `Document::variablesSource` is the authoritative standalone `.chex` text.
  Snapshots, history, serialization, save results, and dirty tracking include
  it separately from project and trajectory JSON.
- Published snapshots leave the shared schema models' editable value slots and
  project config empty. Expression strings remain in the schema-shaped content;
  cached values and config live in `Document::evaluation`.
- The v4 schema embeds those caches in its project and trajectory models.
  Deserialized content can therefore contain cached values as input to a new
  session, including for invalid drafts.
- `evaluation::MaterializeProject`, `MaterializeParameters`,
  `MaterializeTrajectory`, and `MaterializeContent` produce v4 models from a
  snapshot.

## Session

- `session::DocumentStore` owns and publishes immutable `Document` snapshots
  and revisions.
- A commit accepts `DocumentContent`, including expression strings, rather
  than a caller-supplied evaluation projection. Although the shared v4 models
  can also hold cached values for editable expressions and project config,
  commits ignore those supplied caches. The session evaluates the submitted
  content using its own previous evaluation state for reuse and last-valid
  values. This does not discard accepted generation snapshots or output.
- An invalid expression can still be committed and saved as a draft. For
  example, if a waypoint expression refers to an unknown variable, its text
  is retained and a diagnostic is recorded. A previous valid pose may remain
  cached, but it does not make the new expression valid or allow generation.
- The revision starts at zero and advances when a changed commit, successful
  undo or redo, or reload publishes a snapshot.
- `Commit(content, expectedRevision)` provides optimistic concurrency
  checking: a caller reads a snapshot and revision, prepares an edit, and
  submits that revision. If another publication has advanced the session,
  the commit is rejected rather than overwriting newer work. The caller must
  fetch the current state and decide how to reapply its edit.
- The unguarded `Commit(content)` and `UpdateVariables` overloads do not
  perform this stale-revision check. Callers must coordinate their edits.
- Subscribers receive each published snapshot and revision. Listener errors
  can be retrieved with `TakeNotificationErrors`.
- `CommitGeneratedTrajectory(trajectory)` accepts an
  externally generated result after comparing its generated parameters and
  robot config with the current evaluated motion inputs, including when an
  intervening change was reverted. The result must contain consistent inputs
  and output of the correct drive type. Current editable fields are preserved,
  and event anchor times are updated from the new output, including for events
  edited since generation started. Invalid current event drafts do not prevent
  accepting otherwise valid motion, but still block starting a new generation
  through `CanGenerate`. These checks do not prove the generated motion is
  physically correct. If two results have matching inputs, both can be
  accepted; the later result replaces the earlier output.
- For a session-only reset, `DocumentStore::Reload` accepts content directly.
  Prepared reloads are bound to their originating session and revision.

## Evaluation

### Variables, config, and drafts

- A `.chex` file defines named, typed values with units and namespaces. It is
  not a general executable script. For example, a file can declare:

  ```text
  length: Length = 2 m;
  ```

  An editable waypoint can then use an expression such as
  `Pose(length, 0 m, 0 rad)`. Changing `length` can change the evaluated
  waypoint without editing the waypoint expression itself. This snippet is
  illustrative; a usable robot also needs the required `config` declarations.
- The **evaluation context** is the set of names and values available for
  resolving expressions.
- Malformed drafts remain editable and savable, with explicit diagnostics.
  Independent valid declarations remain available for analysis, but the
  published expression context changes only when the entire variables
  document is valid. Reload starts a fresh expression context and reevaluates
  when possible. Persisted values can seed last-valid caches for an invalid
  draft, but do not establish that its current expressions are valid.
- The `config` namespace is materialized into evaluated SI values, and the
  drive type is derived from exactly one wheel-kind namespace. Config
  dimensions, physical values, and geometry are validated outside the generic
  expression library.
- Valid variables are published even when config is invalid. The previous
  config cache is retained, but generation and variable codegen are blocked.
- `config.motor.k_V` populates the cache's `motor.kV` field; `kV` itself is
  reserved as the kilovolt unit.

### Incremental evaluation

- When variables source is unchanged, commits reuse valid declarations,
  config, and unchanged trajectory evaluations.
- For edits confined to existing variable initializers, unaffected declaration
  values, config, and trajectories are reused, including transitive dependency
  tracking. Structural changes and invalid variables/config take conservative
  paths.
- An **identity index** tracks objects by UUID rather than their position in
  a list. For example, it records which trajectory owns a waypoint, constraint,
  or event. This helps detect duplicate UUIDs and match cached values to the
  same objects when they are reordered or moved between trajectories.
- Identity indexes are in-memory evaluation data, not separate saved files.
  Unchanged parts can be shared across snapshots; changed identities are
  updated. Diagnostics are grouped by trajectory when evaluations are reused.
- For changed trajectories with an unchanged context, successfully evaluated
  expressions are reused individually when their source is unchanged; invalid
  expressions are reevaluated.

## History

- `history::SnapshotHistory` records reversible transitions between
  session-owned snapshots; it does not own or publish the current snapshot or
  revision. It rejects transitions based on an unexpected snapshot.
- History stores reversible trajectory changes instead of retaining every
  full snapshot. Variable-only edits retain persistent, structurally shared
  evaluation projections without copying unchanged authored trajectories.
  Other edits store changed waypoints separately and reuse identical generated
  outputs. Projection identity indexes are shared when trajectory identities
  do not change.
- Undo and redo restore cached values and diagnostics without reevaluation.
  Saving does not itself create an undo step.

## Persistence

- `persistence::DocumentPersistence` owns saved-file baselines and
  serialization caches independently of session and history. Its dirty queries
  and `SaveFiles` consume immutable snapshots without publishing changes.
- Use the `Document` overload of `persistence::SerializeDocument` for
  snapshots; it materializes their evaluation caches. The `DocumentContent`
  overload serializes its input as supplied, so passing a snapshot as
  `DocumentContent` omits its separate editable caches from the serialized
  project and trajectories.
- `persistence::ResolveVariablesFile` checks the relative `.chex` path after
  symbolic-link resolution. Missing variables files are reported, never
  silently recreated by save or reload; new projects must explicitly create
  their variables file.
- `SaveFiles` reuses serialized unchanged trajectories from its previous
  snapshot and skips writing regular single-link files whose current bytes
  already match. It still replaces externally modified files, symlinks, and
  hard links. Skipped writes cannot report replacement-permission errors, and
  saves do not lock out concurrent external edits.
- Persistence mutations must not overlap other access; dirty queries can run
  concurrently.

### Save and reload recovery

- For a new project, explicitly create the `.chex` file at the project-relative
  variables path before saving. Save and reload report a missing variables
  file rather than creating it implicitly.
- External edits do not update the in-memory baseline and can be overwritten
  by a save. Choreo does not automatically detect or merge them. Workspace
  reload replaces session state
  and history, so preserve any unsaved work first. Neither reload nor save
  locks out concurrent external writers.
- A save can succeed for some files and fail for others. Check `SaveResult`
  for project, variables, and per-trajectory errors. On partial failure,
  successful files update their baselines, failed files are conservatively
  marked dirty, and unattempted trajectory baselines are retained. Correct the
  reported problem and retry the desired
  snapshot. Validation before file writes can also throw instead of returning
  per-file errors.
- `SaveSerializedSet` writes only the selected files from a serialized
  snapshot. Pass the same `SaveSet`, result, and exact serialized snapshot to
  `DocumentPersistence::MarkSaved`, or to the coordinator's
  `RecordSavedFiles` in its executor context. Unselected baselines are unchanged.
  The coordinator rejects results from another project token; callers must
  serialize writes and apply outcomes in physical write order.
- A trajectory save is not blocked by a project or variables save failure.
  Files can reflect different revisions after a partial save.
- `PersistenceService` binds project files, observes document changes, and
  submits ordinary file saves independently to long-running actors keyed by
  project token and logical file identity. Each actor coalesces consecutive
  pending autosaves; unrelated actors can write in parallel across snapshots.
  If filesystem admission is full, the affected save or deletion reports a
  failure, remains dirty or pending, and is retried when capacity returns.
  An actual filesystem failure is not repeatedly retried by that backlog.
  Structural workspace intents have their own ordered admission; affected
  file work remains ordered while unrelated saves may proceed, including
  during preparation. Lifecycle barriers drain accepted file work. New
  trajectory creates wait for pending deletions to prevent conflicting
  identities from racing on a path.
  It posts per-file running, success, and failure statuses and applies exact
  serialized outcomes in the executor context. A newer edit is saved after an
  older completion; a failure remains visible and can be retried with
  `Retry()`. New-trajectory exclusive creation remains selected until it
  succeeds. The runtime binds files automatically through workspace events;
  an explicit `Bind()` must match the coordinator's existing file binding.
  After quiescing, `FlushAsync()` awaits the latest bound snapshot; critical
  flushes are not cancelled.
  The queue must outlive the service and accepted save completions.
- When retrying after partial success, update the `newTrajectories` set to
  include only files that still need exclusive creation. A trajectory already
  created by the earlier attempt must not be submitted as new again.

### Saved-file tracking

- A successful save updates the baseline for the snapshot that was saved;
  saving an older snapshot does not make a newer version of that file clean
  if their contents differ.
- Use `DocumentPersistence::IsProjectDirty`, `IsVariablesDirty`, and
  `IsTrajectoryFileDirty` for their respective files.
- File dirty checks cache results and successfully parsed saved JSON. They
  compare the complete saved JSON, including unknown properties, and report
  malformed saved data. Variables are compared as source text.

## Workspace

- `workspace::Reload` and `workspace::ReloadFiles` prepare and validate a
  replacement before updating saved baselines, then publish it through the
  session. Listeners therefore observe the new baselines during notification.
- `WorkspaceService::ReloadProject` reads and parses on the filesystem worker,
  then rechecks the project token and revision before applying the result.
- `workspace::CreateProjectFiles` creates a new `.chor` project, `.chex`
  variables file, and mapped `.traj` files. It refuses existing or symlinked
  targets and validates the variables path and trajectory UUID mappings.
- `workspace::CreateTrajectoryFile` creates one new trajectory without
  overwriting an existing file or embedding generated data.
  `workspace::DeleteTrajectoryFile` permanently
  removes a regular trajectory file and reports missing, symlinked, or other
  deletion failures.
- `workspace::WorkspaceService` composes open, replacement, reload, close,
  create, and trajectory file operations with `DocumentCoordinator`. Reads and
  preparation use the same filesystem worker pool as creates, saves, and
  deletes, which use logical-file actors. Completion is posted back to the
  executor context.
  Filesystem operations and close return tasks; in-memory
  project creation returns its result synchronously. An accepted first save or
  trajectory change continues and publishes its terminal status if its caller
  stops waiting. Project tokens and document revisions are rechecked
  before applying reloads or replacement results. Reload and replacement refuse
  unsaved document changes; close also refuses them unless `discardUnsaved` is
  explicitly set. Close and replacement wait for accepted filesystem work,
  including follow-up saves, before checking for unsaved changes. Queued
  reloads revalidate the project and revision before applying results.
  The project-path `OpenProject` overload discovers adjacent `.traj` files and
  the variables file on the worker; duplicate trajectory UUIDs are errors.
  Explicit file maps must also include every adjacent trajectory found during
  discovery.
  Trajectory creation and deletion first update the document and file
  bindings and return after that in-memory commit. Workspace status events
  report the later file outcome; edits remain disabled until the initial file
  attempt completes, including when it fails. File failures are retained for
  persistence retry; failed new-file creation never overwrites an existing
  file. New creates wait for all pending trajectory deletions. Undo cancels a
  pending deletion if it restores that trajectory before the file is removed.
  Use `WorkspaceService::Undo()` and `Redo()` for disk-backed projects so
  structural history changes also restore or delete files. A previously bound
  trajectory reuses its path; one removed before first save uses its name in
  the project directory, with collisions reported instead of overwritten.
  Structural undo and redo follow the same completion and edit-freeze
  contract. Project transitions wait for accepted work and reject new
  workspace requests until the transition ends. Accepted close and replacement
  retries continue if their caller stops waiting; shutdown drains them before
  the workspace and executor are destroyed. Failures after an abandoned wait
  are reported to stderr. First save and disk-backed
  project creation still report their file-creation result directly. The queue
  does not lock out external editors or Git.
  `Shutdown()` stops new requests without stopping the shared coordinator; call
  `WaitForWorkers()` outside the executor context, keeping the executor running
  until its queued work is drained, before destroying the service or executor.
- `CreateInMemoryProject()` opens an unsaved project without filesystem paths
  after the previous project is closed. Edit its trajectories through the
  coordinator; no trajectory files are needed.
  `SaveInMemoryProject()` explicitly creates the first project, variables, and
  trajectory files without replacing existing files. It binds the exact saved
  snapshot, and autosave persists any newer edits after binding. During that
  first save, trajectory additions and removals and undo/redo are rejected
  until the file mappings are established; other edits remain available.
  `DocumentView` exposes these restrictions, and the workspace `first-save`
  status reports when they start and finish.

## Queries

- `queries::AreTrajectoryParametersDirty` (or the session facade's
  `IsTrajectoryDirty`) compares evaluated parameters with the generation
  snapshot. Inactive split and interval settings are ignored. A missing
  snapshot, unavailable active value, or unresolved active constraint is
  dirty; an unknown trajectory ID is an error.
- `queries::IsTrajectoryConfigDirty` compares the current evaluated robot
  config with the trajectory's generation config. It reports dirty if either
  config is missing or the current variables or config are invalid, even when
  a previous valid config remains cached.
- `queries::AreTrajectoryGenerationInputsDirty` combines both checks with
  generation validity, including diagnostics on expressions with stale cached
  values. It can signal that regeneration is needed, while
  `queries::CanGenerate` indicates whether current inputs permit it. Passing
  these eligibility checks does not guarantee that the generator will find a
  solution, or that a returned motion is physically correct.

For example, assuming the trajectory was saved and has a matching generation
snapshot:

- Renaming it, or changing an expression from `2 m` to the equivalent
  `200 cm`, can make its file dirty while leaving its generation parameters
  clean.
- Changing an effective waypoint and then successfully saving makes the file
  clean, but leaves generation parameters dirty until the edit is reverted or
  a matching result is accepted.
- Entering an invalid active waypoint expression may leave parameters
  apparently clean if a matching last-valid value remains cached. The
  combined generation-input check still reports dirty, and `CanGenerate`
  rejects the invalid input.

## Code generation

- Robot code can use generated source for evaluated variable constants and
  trajectory metadata such as names, durations, and endpoint poses. Optional
  ChoreoLib helpers refer to trajectory names or segments; the timed samples
  themselves remain in trajectory data rather than the generated metadata.
- A compatible robot-side runtime must load that trajectory data and use its
  samples to follow the motion. The ChoreoLib currently in this repository is
  legacy and expects v3 trajectory files, while this document layer uses v4.
  Its loader cannot directly consume these v4 files; generated helpers alone
  do not bridge that format difference.
- The application-facing `codegen::WriteFiles` checks the snapshot and passes
  typed project, evaluated variables, and trajectories to the separate
  `choreo::codegen` library in `cpp/choreo_codegen`. It uses evaluated
  standalone declarations, not embedded project variables. Invalid
  variables/config and unsupported language selections produce explicit
  errors.
- Trajectory codegen uses accepted generated output, not editable expression
  caches; it does not duplicate that output to materialize those caches.
- `CodeGenerator` provides the shared typed rendering and file-writing
  interface; `GetCodeGenerator` selects the Java, C++, or Python
  implementation. Use `codegen::WriteFiles` for language switching and
  cross-language cleanup. `choreo::utils` in `cpp/choreo_utils` provides atomic
  file writing for persistence and codegen.
- File generation uses the project's typed `CodeGenConfig`. JSON file-writing
  overloads adapt their settings once and retain their existing defaults.
  Renderers currently convert typed inputs to JSON internally; JSON renderer
  overloads are also available.
- `EvaluatedDocument` is a non-owning view: the project, variable storage, and
  pointed-to trajectories must remain alive throughout each codegen call.
- All variable types, including poses, are generated directly in their
  declared namespace. Inputs have stable ordering: variables by namespace,
  name, and ID; trajectories by name and UUID. Codegen does not rely on
  container iteration order.
- Codegen depends on document-core and expression-evaluation for its typed
  inputs, but not on the application document library.

## Build and test

```sh
cmake -S cpp/choreo_app -B build/app
cmake --build build/app --config Release
ctest --test-dir build/app -C Release --output-on-failure
```

- Workspace and persistence workflows use coroutine tasks. The queue retains
  each operation across worker phases, deferred executor continuations, and
  the internal one-shot callback adapter. Worker phases resume on the existing
  WPILib event loop. The adapter can cancel the wait, but does not cancel the
  underlying operation. Arbitrary awaitables are not yet supported; networking
  remains synchronous.
- The shared utilities package supplies the pinned libcoro `task` header,
  scoped task ownership, a bounded Asio-backed worker pool, executor dispatch, and
  one-shot callback adapters. The WPILib loop executor provides timers.
  Task scopes and the executor must outlive their suspended tasks. Callback
  completion must be delivered while the executor is accepting work. Cancelling
  a worker wait does not interrupt the worker function; its inputs must remain
  independently owned.
- For a local 101-trajectory commit benchmark, run
  `build/app/Release/choreo_document_app_test --benchmark` (adjust the
  executable path for the build generator).
- For the save benchmark, run
  `build/app/Release/choreo_document_save_test build/app --benchmark`.
- Native server composition needs a WPILib networking target and the document
  API integration source, which is currently absent. CMake also accepts an
  available `wpinet` target; the standalone server uses source-built WPILib.
  See the [API server build instructions](../../api/cpp/README.md).
