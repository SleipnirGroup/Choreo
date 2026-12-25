# Backend application architecture

This editable diagram describes the current C++ backend. Later plan steps can
extend it without implying that future services already exist.

## Ownership and execution

The thread groups show where work runs, not ownership. The runtime owns the
components shown; the coordinator contains its document state. The arrow shows
that the filesystem queue owns its shared worker pool and file actors.

```mermaid
flowchart LR
  subgraph Runtime["ApplicationRuntime"]
    direction LR
    subgraph EventLoop["Event-loop thread"]
      direction TB
      Executor["SequentialExecutor<br/>task dispatch"]
      Server["API server<br/>owned request tasks"]
      Operations["ServiceOperations<br/>owned accepted tasks"]
      Workspace["WorkspaceService"]
      Persistence["PersistenceService"]
      FileQueue["FilesystemQueue<br/>operation coordination"]
      subgraph Coordinator["DocumentCoordinator"]
        direction LR
        Store["DocumentStore<br/>snapshots + history"]
        Baselines["DocumentPersistence<br/>saved baselines"]
      end
    end
    subgraph FileWorkers["Filesystem worker pool"]
      Worker["Project preparation"]
      Actors["Long-running logical-file actors"]
    end
    subgraph NetworkWorkers["Bounded network worker pool"]
      StaticFiles["Static-file reads"]
    end
  end

  FileQueue -->|owns and starts| Worker
  FileQueue -->|owns and starts| Actors
  Server -->|owns and starts| StaticFiles
  Server -.->|admit independent work| Operations
  Operations -->|publish status| Coordinator
```

The runtime owns the coordinator, services, and their shared filesystem
queue. The queue owns the actors and their shared Asio worker pool. The document coordinator owns the session,
saved-file baselines, project token, and document/status subscriptions. The
coordinator and service logic operate on the sequential executor; the worker
and actors perform filesystem work away from that context. Other application work and runtime
startup and shutdown orchestration may run on other threads. `libcoro` tasks are owned by executor-confined scopes; callback
and worker completions reserve delivery before starting. Cancellation stops a
wait, not an already-running filesystem phase, and accepted filesystem work retains lifecycle admission through completion.

Long-running API work is admitted to `ServiceOperations`, not retained by its
connection. A route returns the admitted operation ID promptly; status events
and sequenced project-lifetime snapshots provide progress and reconnection
resynchronization, including when completion precedes the acknowledgement.

Workspace and persistence are peers, not owners of one another. They exchange
file bindings and document changes through the coordinator's deferred
notifications. The coordinator is the authority for file bindings; persistence
checks the current bindings and snapshot when scheduling a save. Ordinary
autosaves on different file actors can overlap, including across snapshots;
each actor applies its result on the event-loop thread before starting its next
operation. Pending deletions use file actors, and new trajectory creates wait
for those deletions to prevent path collisions. A separate structural-intent
queue preserves workspace order and waits for earlier work on affected
trajectories; unrelated file work can proceed before and during those intents.
Lifecycle barriers drain earlier admitted file work, and project transitions
wait for accepted work, including follow-up saves. Drained actors are retired
on project transitions, and accepted close and replacement retries survive an
abandoned caller and are drained at shutdown. This does not lock out
external editors or Git.

Up to 1,024 structural intents and independent file operations may be
outstanding. Overload is reported explicitly; rejected autosaves and deletions
retain their dirty or pending state and retry when capacity returns. Lifecycle
transitions and drain barriers do not consume these slots. A multi-file
operation submits no more than 1,024 actor requests at once.

## Runtime flow

```mermaid
sequenceDiagram
  actor Caller
  participant Workspace
  participant FileQueue as FilesystemQueue
  participant Coordinator
  participant Persistence as PersistenceService
  participant Writer as Filesystem worker
  participant Actors as Logical-file actors
  participant Disk

  alt In-memory project
    Caller->>Workspace: Create in-memory project
    Workspace->>Coordinator: Open without a saved baseline
    Note over Caller,Coordinator: Edit and accept generated results in memory.
    Caller->>Workspace: Explicit first save with paths
  else Disk-backed project
    Caller->>Workspace: Open / create / reload
  end
  Workspace->>FileQueue: Submit structural intent or lifecycle operation
  FileQueue->>Coordinator: Revalidate project and bindings
  FileQueue->>Writer: Run file work
  Writer->>Disk: Read files and prepare changes
  FileQueue->>Actors: Create or delete files
  Actors->>Disk: Exclusive creates and deletes
  Writer-->>FileQueue: Post result to event-loop thread
  FileQueue-->>Workspace: Apply completion
  Workspace->>Coordinator: Apply result, baselines, and file bindings
  Coordinator-->>Persistence: Deferred file-binding event

  Caller->>Coordinator: Edit document
  Coordinator-->>Persistence: Deferred snapshot event
  Persistence->>Coordinator: Capture current snapshot and bindings
  Persistence->>FileQueue: Admit independent file saves
  FileQueue->>Actors: Run file saves in parallel
  Actors->>Disk: Atomic file replacements
  Actors-->>FileQueue: Exact serialized snapshot and outcomes
  FileQueue-->>Persistence: Apply completion
  Persistence->>Coordinator: Apply baselines and per-file statuses
  Note over Coordinator,Persistence: Pending saves for each file are coalesced independently.
```

In-memory projects have no file bindings and need no disk access. Validated
generated results can be accepted in memory. An explicit first save creates the
project files and binds them for subsequent autosaves, retaining newer edits.
Generated results are validated against the current in-memory inputs and
accepted immediately, including when input saves fail. Their trajectory file
can be saved independently of project and variables files. Ordinary edits and
new trajectory creation cannot inject generated data around this path.

Close and reload wait for outstanding file work; close also rejects unsaved
changes unless the caller explicitly requests discard. Workspace trajectory
operations coordinate document history, file bindings, and physical creation
or permanent deletion. A structural change is committed in memory first;
the request then returns, while workspace status events report the initial disk
attempt. Edits remain frozen until that attempt finishes, even if it fails.
Failed file creates and deletes remain pending and are retried by persistence.
New files are created without replacing existing files and wait for pending
deletions. Undo cancels a pending deletion when it restores that trajectory.
Project transitions reject new workspace requests while draining previously
accepted work. This is not a
transaction against external changes or a crash across multiple files. The
sequential executor must continue running while workspace work drains, because
it applies and validates completions.

The application must negotiate shutdown before destroying the runtime. Shutdown
rejects an unsaved in-memory project unless explicitly discarded; destruction
cannot cancel itself or preserve such a project, and reports a contract
violation if shutdown was not completed.
After that check, the runtime stops API ingress and drains accepted service
tasks before stopping new workspace requests. It drains workspace work without
blocking the event loop, quiesces document changes, and flushes the latest
bound snapshot. It then shuts down persistence and joins the actors and shared worker pool off
the event-loop thread before stopping the coordinator. Flush failures are reported;
the caller can correct them and retry shutdown, or explicitly discard
remaining unsaved work after a failure has been reported.

## Future extensions

- **Step 4:** add generation jobs and code generation. Use project tokens and
  in-memory result validation; follow the saved-input requirements for codegen.
- **Step 5:** expose gesture-based editing and undo/redo through the coordinator.
- **Step 6:** add field-readiness services. External edits are not reconciled
  while a project is open and may be overwritten by autosave.
- **Step 7:** connect HTTP/WebSocket routes to workspace, document,
  persistence, generation, and status operations.
