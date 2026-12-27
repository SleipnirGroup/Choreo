import type { ProjectFile, TrajectoryFile } from "@choreo/document";
import type { DocumentContents, TrajectoryEntry } from "./DocumentFiles";

export interface SessionDocument {
  readonly revision: number;
  readonly sessionRevision: number;
  readonly project: ProjectFile;
  readonly variablesSource: string;
  readonly contents: DocumentContents;
  replace(contents: DocumentContents): void;
}

export interface FileCommands {
  getDeployRoot(): Promise<string>;
  setDeployRoot(root: string): Promise<void>;
  readV4Project(fileName: string, root: string): Promise<ProjectFile>;
  readAllV4Trajectories(root: string): Promise<TrajectoryEntry[]>;
  readVariables(relativePath: string, root: string): Promise<string>;
  createVariables(
    relativePath: string,
    source: string,
    root: string
  ): Promise<void>;
  writeV4Project(
    fileName: string,
    project: ProjectFile,
    root: string
  ): Promise<void>;
  writeV4Trajectory(
    fileName: string,
    trajectory: TrajectoryFile,
    root: string
  ): Promise<void>;
  renameV4Trajectory(from: string, to: string, root: string): Promise<void>;
  deleteV4Trajectory(fileName: string, root: string): Promise<void>;
  writeVariables(
    relativePath: string,
    source: string,
    root: string
  ): Promise<void>;
  cancelAllV4(): Promise<void>;
}

export type ProjectLocation = { root: string; fileName: string };

/** Coordinates disk operations without taking ownership of document contents. */
export class ProjectSession {
  private location: ProjectLocation | null = null;
  private transitioning = false;
  private saving = false;
  private cleanRevision: number;
  private persistedTrajectories = new Set<string>();

  constructor(
    readonly document: SessionDocument,
    private readonly files: FileCommands
  ) {
    this.cleanRevision = document.revision;
  }

  get currentLocation(): ProjectLocation | null {
    return this.location === null ? null : { ...this.location };
  }

  get isTransitioning(): boolean {
    return this.transitioning;
  }

  get isDirty(): boolean {
    return this.document.revision !== this.cleanRevision;
  }

  private async saveCurrent(): Promise<void> {
    if (this.location === null)
      throw new Error("The project has no save location");
    const { root, fileName } = this.location;
    const revision = this.document.revision;
    const session = this.document.sessionRevision;
    const contents = structuredClone(this.document.contents);
    const fileNames = new Set<string>();
    for (const entry of contents.trajectories) {
      const name = entry.fileName.toLowerCase();
      if (fileNames.has(name)) {
        throw new Error(`Duplicate trajectory filename: ${entry.fileName}`);
      }
      fileNames.add(name);
    }
    for (const entry of contents.trajectories) {
      const previous = [...this.persistedTrajectories].find(
        (name) =>
          name !== entry.fileName &&
          name.toLowerCase() === entry.fileName.toLowerCase()
      );
      if (previous === undefined) continue;
      await this.files.renameV4Trajectory(previous, entry.fileName, root);
      this.persistedTrajectories.delete(previous);
      this.persistedTrajectories.add(entry.fileName);
      if (
        session !== this.document.sessionRevision ||
        revision !== this.document.revision
      ) {
        throw new Error("The project changed while saving. Please try again.");
      }
    }
    const writes = [
      this.files.writeV4Project(fileName, contents.project, root),
      this.files.writeVariables(
        contents.project.variablesFile,
        contents.variablesSource,
        root
      ),
      ...contents.trajectories.map(async (entry) => {
        await this.files.writeV4Trajectory(
          entry.fileName,
          entry.document,
          root
        );
        this.persistedTrajectories.add(entry.fileName);
      })
    ];
    const results = await Promise.allSettled(writes);
    const errors = results.flatMap((result) =>
      result.status === "rejected" ? [result.reason] : []
    );
    if (errors.length > 0)
      throw new AggregateError(errors, "Could not save project files");
    if (
      session !== this.document.sessionRevision ||
      revision !== this.document.revision
    ) {
      throw new Error("The project changed while saving. Please try again.");
    }
    const retained = new Set(
      contents.trajectories.map((entry) => entry.fileName)
    );
    for (const name of this.persistedTrajectories) {
      if (retained.has(name)) continue;
      if (
        session !== this.document.sessionRevision ||
        revision !== this.document.revision
      ) {
        throw new Error("The project changed while saving. Please try again.");
      }
      await this.files.deleteV4Trajectory(name, root);
      this.persistedTrajectories.delete(name);
    }
    if (
      session !== this.document.sessionRevision ||
      revision !== this.document.revision
    ) {
      throw new Error("The project changed while saving. Please try again.");
    }
    this.cleanRevision = revision;
  }

  async save(): Promise<void> {
    if (this.transitioning || this.saving)
      throw new Error("Another project operation is in progress");
    this.saving = true;
    try {
      await this.saveCurrent();
    } finally {
      this.saving = false;
    }
  }

  async open(location: ProjectLocation, discardUnsaved = false): Promise<void> {
    if (this.transitioning || this.saving)
      throw new Error("Another project operation is in progress");
    this.transitioning = true;
    try {
      if (this.location !== null) {
        await this.saveCurrent();
      } else if (
        !discardUnsaved &&
        this.document.revision !== this.cleanRevision
      ) {
        throw new Error("The unsaved project has changes");
      }
      const revision = this.document.revision;
      const session = this.document.sessionRevision;
      const previousRoot = await this.files.getDeployRoot();
      if (
        revision !== this.document.revision ||
        session !== this.document.sessionRevision
      ) {
        throw new Error("The project changed while opening. Please try again.");
      }
      await this.files.cancelAllV4();
      await this.files.setDeployRoot(location.root);
      try {
        const [projectResult, trajectoriesResult] = await Promise.allSettled([
          this.files.readV4Project(location.fileName, location.root),
          this.files.readAllV4Trajectories(location.root)
        ]);
        if (projectResult.status === "rejected") throw projectResult.reason;
        if (trajectoriesResult.status === "rejected")
          throw trajectoriesResult.reason;
        const project = projectResult.value;
        const trajectories = trajectoriesResult.value;
        const variablesSource = await this.files.readVariables(
          project.variablesFile,
          location.root
        );
        if (
          revision !== this.document.revision ||
          session !== this.document.sessionRevision
        ) {
          throw new Error(
            "The project changed while opening. Please try again."
          );
        }
        this.document.replace({ project, variablesSource, trajectories });
        this.location = { ...location };
        this.persistedTrajectories = new Set(
          trajectories.map((entry) => entry.fileName)
        );
        this.cleanRevision = this.document.revision;
      } catch (error) {
        try {
          await this.files.setDeployRoot(previousRoot);
        } catch (restoreError) {
          throw new AggregateError(
            [error, restoreError],
            "Could not open project or restore its previous root"
          );
        }
        throw error;
      }
    } finally {
      this.transitioning = false;
    }
  }

  async startNew(
    contents: DocumentContents,
    discardUnsaved = false
  ): Promise<void> {
    if (this.transitioning || this.saving)
      throw new Error("Another project operation is in progress");
    this.transitioning = true;
    try {
      if (this.location !== null) {
        await this.saveCurrent();
      } else if (!discardUnsaved && this.isDirty) {
        throw new Error("The unsaved project has changes");
      }
      const revision = this.document.revision;
      const session = this.document.sessionRevision;
      await this.files.cancelAllV4();
      if (
        revision !== this.document.revision ||
        session !== this.document.sessionRevision
      ) {
        throw new Error(
          "The project changed while creating a new project. Please try again."
        );
      }
      this.document.replace(contents);
      this.location = null;
      this.persistedTrajectories.clear();
      this.cleanRevision = this.document.revision;
    } finally {
      this.transitioning = false;
    }
  }

  async saveAs(location: ProjectLocation): Promise<void> {
    if (this.transitioning || this.saving)
      throw new Error("Another project operation is in progress");
    this.transitioning = true;
    try {
      if (this.location !== null) await this.saveCurrent();
      const revision = this.document.revision;
      const session = this.document.sessionRevision;
      const previousRoot = await this.files.getDeployRoot();
      if (
        revision !== this.document.revision ||
        session !== this.document.sessionRevision
      ) {
        throw new Error("The project changed while saving. Please try again.");
      }
      const source = this.document.variablesSource;
      const variablesFile = this.document.project.variablesFile;
      const sameDirectory =
        this.location !== null && this.location.root === location.root;
      await this.files.setDeployRoot(location.root);
      try {
        if (!sameDirectory) {
          await this.files.createVariables(
            variablesFile,
            source,
            location.root
          );
        }
        if (
          revision !== this.document.revision ||
          session !== this.document.sessionRevision
        ) {
          throw new Error(
            "The project changed while saving. The new variables file may already exist."
          );
        }
      } catch (error) {
        try {
          await this.files.setDeployRoot(previousRoot);
        } catch (restoreError) {
          throw new AggregateError(
            [error, restoreError],
            "Could not save project or restore its previous root"
          );
        }
        throw error;
      }
      this.location = { ...location };
      if (!sameDirectory) this.persistedTrajectories.clear();
      await this.saveCurrent();
    } finally {
      this.transitioning = false;
    }
  }
}
