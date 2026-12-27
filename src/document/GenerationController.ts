import type {
  ProgressUpdateMessage,
  ProjectFile,
  TrajectoryFile
} from "@choreo/document";
import {
  mergeGeneratedOutput,
  type DocumentExpressionClient
} from "@choreo/document-service";
export interface GenerationDocument {
  readonly sessionRevision: number;
  readonly variablesRevision: number;
  readonly project: ProjectFile;
  readonly trajectories: {
    get(uuid: string): { readonly document: TrajectoryFile } | undefined;
  };
  applyGeneratedTrajectory(uuid: string, trajectory: TrajectoryFile): void;
}

type Generator = {
  listen(
    handle: number,
    ready: () => void,
    progress: (message: ProgressUpdateMessage) => void
  ): Promise<() => void>;
  generate(
    project: ProjectFile,
    trajectory: TrajectoryFile,
    handle: number
  ): Promise<TrajectoryFile>;
  cancel(handle: number): Promise<void>;
};

type Run = {
  handle: number;
  abort: AbortController;
  started: boolean;
  workerFinished: boolean;
  ready: boolean;
  finished: boolean;
  cancelled: boolean;
  readyOrFinished: Promise<void>;
  signalReadyOrFinished: () => void;
  cancellation?: Promise<void>;
};

export class GenerationController {
  private static nextHandle = 1;
  private readonly running = new Map<string, Run>();

  constructor(
    private readonly document: GenerationDocument,
    private readonly expressions: Pick<
      DocumentExpressionClient,
      "evaluateGeneration" | "evaluateMotion"
    >,
    private readonly generator: Generator,
    private readonly isContextCurrent: () => boolean
  ) {}

  async cancel(uuid: string): Promise<void> {
    const run = this.running.get(uuid);
    if (!run) throw new Error("Trajectory is not generating");
    run.cancelled = true;
    run.abort.abort();
    if (!run.started || run.workerFinished) return;
    await run.readyOrFinished;
    if (!run.ready || run.finished || run.workerFinished) return;
    run.cancellation ??= this.generator.cancel(run.handle);
    await run.cancellation;
  }

  async cancelAll(): Promise<void> {
    const results = await Promise.allSettled(
      [...this.running.keys()].map((uuid) => this.cancel(uuid))
    );
    const failures = results.flatMap((result) =>
      result.status === "rejected" ? [result.reason] : []
    );
    if (failures.length > 0) {
      throw new AggregateError(failures, "Could not cancel all generators");
    }
  }

  async generate(
    uuid: string,
    onProgress: (message: ProgressUpdateMessage) => void
  ): Promise<void> {
    if (this.running.has(uuid)) {
      throw new Error("Trajectory is already generating");
    }
    if (!this.isContextCurrent()) {
      throw new Error("A valid current expression context is required");
    }
    const entry = this.document.trajectories.get(uuid);
    if (!entry) throw new Error("Trajectory no longer exists");
    if (GenerationController.nextHandle > Number.MAX_SAFE_INTEGER) {
      throw new Error("Generator handles exhausted");
    }
    const handle = GenerationController.nextHandle++;
    let signalReadyOrFinished = () => {};
    const readyOrFinished = new Promise<void>((resolve) => {
      signalReadyOrFinished = resolve;
    });
    const run: Run = {
      handle,
      abort: new AbortController(),
      started: false,
      workerFinished: false,
      ready: false,
      finished: false,
      cancelled: false,
      readyOrFinished,
      signalReadyOrFinished
    };
    this.running.set(uuid, run);
    const session = this.document.sessionRevision;
    const variables = this.document.variablesRevision;
    const project = structuredClone(this.document.project);
    const initial = structuredClone(entry.document);
    const ensureContext = () => {
      if (run.cancelled) throw new Error("Trajectory generation cancelled");
      if (
        session !== this.document.sessionRevision ||
        variables !== this.document.variablesRevision ||
        !this.isContextCurrent()
      ) {
        throw new Error("Expression context changed during generation");
      }
    };
    let unlisten: (() => void) | undefined;
    try {
      const submitted = await this.expressions.evaluateGeneration(
        initial,
        run.abort.signal
      );
      ensureContext();
      unlisten = await this.generator.listen(
        handle,
        () => {
          run.ready = true;
          run.signalReadyOrFinished();
        },
        (message) => {
          if (
            !run.cancelled &&
            session === this.document.sessionRevision &&
            variables === this.document.variablesRevision &&
            this.isContextCurrent()
          ) {
            onProgress(message);
          }
        }
      );
      ensureContext();
      project.config = submitted.config;
      run.started = true;
      let generated: TrajectoryFile;
      try {
        generated = await this.generator.generate(
          project,
          submitted.trajectory,
          handle
        );
      } finally {
        run.workerFinished = true;
        run.signalReadyOrFinished();
      }
      ensureContext();
      const currentEntry = this.document.trajectories.get(uuid);
      if (!currentEntry)
        throw new Error("Trajectory was deleted during generation");
      const currentDocument = currentEntry.document;
      const currentFingerprint = JSON.stringify(currentDocument);
      const current = await this.expressions.evaluateMotion(
        structuredClone(currentDocument),
        run.abort.signal
      );
      ensureContext();
      if (
        JSON.stringify(this.document.trajectories.get(uuid)?.document) !==
        currentFingerprint
      ) {
        throw new Error("The project changed while checking generated output");
      }
      const merged = mergeGeneratedOutput(submitted, current, generated);
      if (merged === null) {
        throw new Error("Trajectory inputs changed during generation");
      }
      this.document.applyGeneratedTrajectory(uuid, merged);
    } finally {
      run.finished = true;
      run.signalReadyOrFinished();
      try {
        unlisten?.();
      } finally {
        this.running.delete(uuid);
      }
    }
  }
}
