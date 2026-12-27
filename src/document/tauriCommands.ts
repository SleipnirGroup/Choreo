import { invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";
import type {
  ProgressUpdateMessage,
  ProjectFile,
  TrajectoryFile
} from "@choreo/document";
import type { CustomFieldData } from "./schema/DocumentTypes";
import { DEFAULT_VARIABLES_SOURCE } from "./defaultVariables";
import { OrderedFileOperations } from "./orderedFileOperations";
export type ChoreoError = { type: string; content: string };
export type ChoreoResult<T> = T | ChoreoError;
type OpenFilePayload = { dir: string; name: string };
const v4FileOperations = new OrderedFileOperations();
async function requireDeployRoot(expectedRoot: string): Promise<void> {
  const actualRoot = await invoke<string>("get_deploy_root");
  if (actualRoot !== expectedRoot) {
    throw new Error("The project changed before the file could be saved.");
  }
}
export const Commands = {
  /**
   * @returns The estimate of available parallelism from Rust's std::thread
   */
  getWorkerCount: () => invoke<number>("get_worker_count"),

  /**
   * Opens the specified directory in the system's file explorer.
   *
   * @param path The path of the directory to open.
   * @returns `void`
   */
  openInExplorer: (path: string) => invoke<void>("open_in_explorer", { path }),
  /**
   * Opens a file dialog for the user to select a file to open, only permits `.chor` files.
   *
   * @returns The path of the file that the user selected, or `null` if the user canceled the dialog.
   */
  openProjectDialog: () => invoke<OpenFilePayload>("open_project_dialog"),

  /**
   * Sets an application-wide directory path that will be used as the root for all file operations.
   *
   * @param dir The directory path to set as the root.
   * @returns `void`
   */
  setDeployRoot: (dir: string) =>
    v4FileOperations.changeRoot(() => invoke<void>("set_deploy_root", { dir })),
  /**
   * Gets the application-wide directory path that is used as the root for all file operations.
   *
   * @returns The directory path that is set as the root.
   */
  getDeployRoot: () =>
    v4FileOperations.run(() => invoke<string>("get_deploy_root")),

  readV4Project: (fileName: string, expectedRoot: string) =>
    v4FileOperations.runInProject(async () => {
      await requireDeployRoot(expectedRoot);
      return invoke<ProjectFile>("read_v4_project", { fileName });
    }),

  writeV4Project: (
    fileName: string,
    document: ProjectFile,
    expectedRoot: string
  ) =>
    v4FileOperations.write(
      `project:${fileName}`,
      document,
      (snapshot) =>
        invoke<void>("write_v4_project", { fileName, document: snapshot }),
      () => requireDeployRoot(expectedRoot)
    ),

  readAllV4Trajectories: (expectedRoot: string) =>
    v4FileOperations.runInProject(async () => {
      await requireDeployRoot(expectedRoot);
      return invoke<{ fileName: string; document: TrajectoryFile }[]>(
        "read_all_v4_trajectories"
      );
    }),

  writeV4Trajectory: (
    fileName: string,
    document: TrajectoryFile,
    expectedRoot: string
  ) =>
    v4FileOperations.write(
      `trajectory:${fileName}`,
      document,
      (snapshot) =>
        invoke<void>("write_v4_trajectory", { fileName, document: snapshot }),
      () => requireDeployRoot(expectedRoot)
    ),

  renameV4Trajectory: (from: string, to: string, expectedRoot: string) =>
    v4FileOperations.remove(
      `trajectory:${from}`,
      () => invoke<void>("rename_v4_trajectory", { from, to }),
      () => requireDeployRoot(expectedRoot)
    ),

  writeJavaCodegen: (
    outputRoot: string,
    files: Record<string, string>,
    expectedRoot: string
  ) =>
    v4FileOperations.runInProject(async () => {
      await requireDeployRoot(expectedRoot);
      await invoke<void>("write_java_codegen", { outputRoot, files });
    }),

  deleteJavaCodegen: (
    outputRoot: string,
    names: string[],
    expectedRoot: string
  ) =>
    v4FileOperations.runInProject(async () => {
      await requireDeployRoot(expectedRoot);
      await invoke<void>("delete_java_codegen", { outputRoot, names });
    }),

  deleteV4Trajectory: (fileName: string, expectedRoot: string) =>
    v4FileOperations.remove(
      `trajectory:${fileName}`,
      () => invoke<void>("delete_v4_trajectory", { fileName }),
      () => requireDeployRoot(expectedRoot)
    ),

  readVariables: (relativePath: string, expectedRoot: string) =>
    v4FileOperations.runInProject(async () => {
      await requireDeployRoot(expectedRoot);
      return invoke<string>("read_variables", { relativePath });
    }),

  writeVariables: (
    relativePath: string,
    source: string,
    expectedRoot: string
  ) =>
    v4FileOperations.write(
      `variables:${relativePath}`,
      source,
      (snapshot) =>
        invoke<void>("write_variables", { relativePath, source: snapshot }),
      () => requireDeployRoot(expectedRoot)
    ),

  createDefaultVariables: (
    expectedRoot: string,
    source: string = DEFAULT_VARIABLES_SOURCE
  ) =>
    v4FileOperations.runInProject(async () => {
      await requireDeployRoot(expectedRoot);
      return invoke<void>("create_default_variables", { source });
    }),

  createVariables: (
    relativePath: string,
    source: string,
    expectedRoot: string
  ) =>
    v4FileOperations.runInProject(async () => {
      await requireDeployRoot(expectedRoot);
      return invoke<void>("create_variables", { relativePath, source });
    }),

  expressionServiceUrl: () => invoke<string>("expression_service_url"),

  activateNativeBuild: (version: string) =>
    invoke<void>("activate_native_build", { version }),

  generateV4: (
    project: ProjectFile,
    trajectory: TrajectoryFile,
    handle: number
  ) => invoke<TrajectoryFile>("generate_v4", { project, trajectory, handle }),

  cancelV4: (handle: number) => invoke<void>("cancel_v4_generator", { handle }),

  cancelAllV4: () => invoke<void>("cancel_all_v4_generators"),

  openV4DiagnosticZip: (
    project: ProjectFile,
    trajectories: TrajectoryFile[],
    variables: string
  ) =>
    invoke<void>("open_v4_diagnostic_file", {
      project,
      trajectories,
      variables
    }),

  /**
   * If the application was opened via CLI and a file was specified, this will return the path of that file.
   *
   * @returns The path of the file that was opened via CLI, or `null` if no file was specified.
   */
  requestedProject: () => invoke<OpenFilePayload | null>("requested_file"),

  /**
   * Sets the directory path to push generated Java files to.
   */
  selectCodegenFolder: () => invoke<string>("select_codegen_folder"),

  selectFieldJSON: () => invoke<CustomFieldData>("select_field_json")
};

export const nativeGenerator = {
  async listen(
    handle: number,
    ready: () => void,
    progress: (message: ProgressUpdateMessage) => void
  ): Promise<() => void> {
    const stopReady = await listen(`v4-solver-ready-${handle}`, ready);
    try {
      const stopProgress = await listen<ProgressUpdateMessage>(
        `v4-solver-status-${handle}`,
        (event) => progress(event.payload)
      );
      return () => {
        stopReady();
        stopProgress();
      };
    } catch (error) {
      stopReady();
      throw error;
    }
  },
  generate: Commands.generateV4,
  cancel: Commands.cancelV4
};
