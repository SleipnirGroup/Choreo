import { path, window as tauriWindow } from "@tauri-apps/api";
import { ask, open, save } from "@tauri-apps/plugin-dialog";
import { UnlistenFn } from "@tauri-apps/api/event";
import { DocumentStore, SelectableItemTypes } from "./DocumentModel";

import hotkeys from "hotkeys-js";
import { IReactionDisposer, reaction } from "mobx";
import { applySnapshot, getSnapshot } from "mobx-state-tree";
import { toast, ToastContentProps } from "react-toastify";
import LocalStorageKeys from "../util/LocalStorageKeys";
import { safeGetIdentifier } from "../util/mobxutils";
import { EventMarker, type Waypoint } from "./schema/DocumentTypes";
import {
  ConstraintDataObjects,
  IConstraintDataStore,
  defineCreateConstraintData
} from "./ConstraintDataStore";
import {
  ConstraintDefinitions,
  ConstraintKey,
  ConstraintDataTypeMap
} from "./UIData";
import {
  ConstraintStore,
  IConstraintStore,
  IWaypointScope
} from "./ConstraintStore";
import { EventMarkerStore, IEventMarkerStore } from "./EventMarkerStore";
import {
  IHolonomicWaypointStore,
  HolonomicWaypointStore as WaypointStore
} from "./HolonomicWaypointStore";
import { ViewLayerDefaults } from "./UIData";
import { SavingState, UIStateStore } from "./UIStateStore";
import { findUUIDIndex } from "./path/utils";
import { ChoreoError, Commands } from "./tauriCommands";
import { tracing } from "./tauriTracing";
import {
  cancelTrajectoryFreshness,
  cancelTrajectoryGeneration,
  checkTrajectoryFreshness,
  currentExpressions,
  generateTrajectory
} from "./GenerationIntegration";
import { ProjectSession } from "./ProjectSession";
import { newProject as createProject, newTrajectory } from "./DocumentFiles";
import { DEFAULT_VARIABLES_SOURCE } from "./defaultVariables";
import { generateJavaFiles, validateJavaSettings } from "./JavaCodegen";
import { sameGenerationInputs } from "@choreo/document-service";
import { projectRelativePath } from "../util/projectRelativePath";

export type OpenFilePayload = {
  name: string;
  dir: string;
};

export const uiState = UIStateStore.create({
  settingsTab: 0,
  projectSavingState: SavingState.NO_LOCATION,
  projectSaveTime: new Date(),
  layers: ViewLayerDefaults
});
type ConstraintDataConstructor<K extends ConstraintKey> = (
  data: Partial<ConstraintDataTypeMap[K]>
) => IConstraintDataStore<K>;

type ConstraintDataConstructors = {
  [key in ConstraintKey]: ConstraintDataConstructor<key>;
};
export type EnvConstructors = {
  WaypointStore: (config: Waypoint) => IHolonomicWaypointStore;
  EventMarkerStore: (marker: EventMarker) => IEventMarkerStore;
  ConstraintData: ConstraintDataConstructors;
  ConstraintStore: <K extends ConstraintKey>(
    type: K,
    data: Partial<ConstraintDataTypeMap[K]>,
    enabled: boolean,
    from: IWaypointScope,
    to?: IWaypointScope,
    uuid?: string
  ) => IConstraintStore;
};
function getConstructors(): EnvConstructors {
  const keys = Object.keys(ConstraintDefinitions) as ConstraintKey[];
  const constraintDataConstructors = Object.fromEntries(
    keys.map(
      <K extends ConstraintKey>(key: K) =>
        [key, defineCreateConstraintData(key, ConstraintDefinitions[key])] as [
          K,
          (
            data: Partial<ConstraintDataTypeMap[K]>
          ) => (typeof ConstraintDataObjects)[K]["Type"]
        ]
    )
  ) as ConstraintDataConstructors;

  return {
    WaypointStore: (waypoint: Waypoint) => WaypointStore.create(waypoint),
    EventMarkerStore: (marker: EventMarker): IEventMarkerStore => {
      const m = EventMarkerStore.create({
        name: marker.name,
        from: {
          target: marker.from.target,
          targetTime: marker.from.targetTime,
          offset: marker.from.offset
        },
        uuid: marker.uuid,
        enabled: marker.enabled
      });
      return m;
    },
    ConstraintData: constraintDataConstructors,
    ConstraintStore: <K extends ConstraintKey>(
      type: K,
      data: Partial<ConstraintDataTypeMap[K]>,
      enabled: boolean,
      from: IWaypointScope,
      to?: IWaypointScope,
      uuid?: string
    ) => {
      const store = ConstraintStore.create({
        from,
        to,
        uuid: uuid ?? crypto.randomUUID(),
        data: constraintDataConstructors[type](data),
        enabled
      });
      store.data.deserPartial(data);
      return store;
    }
  };
}

const env = {
  selectedSidebar: () => safeGetIdentifier(doc.selectedSidebarItem),
  hoveredItem: () => safeGetIdentifier(doc.hoveredSidebarItem),
  select: (item: SelectableItemTypes) => select(item),
  selected: (item: SelectableItemTypes) => doc.selected(item),
  hover: (item: SelectableItemTypes) => hover(item),
  hovered: (item: SelectableItemTypes) => doc.hovered(item),
  withoutUndo: (callback: any) => {
    withoutUndo(callback);
  },
  startGroup: (callback: any) => {
    startGroup(callback);
  },
  stopGroup: () => {
    stopGroup();
  },
  history: () => doc.history,
  generateTrajectory: (uuid: string): Promise<void> => generateTrajectory(uuid),
  checkTrajectoryFreshness: (uuid: string): Promise<void> =>
    checkTrajectoryFreshness(uuid),
  cancelTrajectoryFreshness: (uuid: string): void =>
    cancelTrajectoryFreshness(uuid),
  cancelTrajectoryGeneration: (uuid: string): Promise<void> =>
    cancelTrajectoryGeneration(uuid),
  setBatchGenerating: (running: boolean): void =>
    uiState.setBatchGenerating(running),
  exporter: (uuid: string) => writeTrajectory(uuid),
  create: getConstructors()
};
export type Env = typeof env;
export const doc = DocumentStore.create(
  {
    type: "Swerve",
    pathlist: {
      defaultPath: undefined
    },
    name: "Untitled",
    selectedSidebarItem: undefined,
    codegen: {
      root: null,
      genVars: true,
      genTrajData: true,
      useChoreoLib: true
    }
  },
  env
);
doc.pathlist.addDefaultPath();
export const projectSession = new ProjectSession(doc, {
  ...Commands,
  cancelAllV4: async () => {
    if (uiState.batchGenerating) await doc.cancelGenerationBatch();
    await currentExpressions()?.generator?.cancelAll();
    await Commands.cancelAllV4();
  }
});
let operations: Promise<void> = Promise.resolve();
export function enqueueProjectOperation<T>(
  operation: () => Promise<T>
): Promise<T> {
  const result = operations.then(operation);
  operations = result.then(
    () => undefined,
    () => undefined
  );
  return result;
}

function freshDocument() {
  return {
    project: createProject("Untitled"),
    variablesSource: DEFAULT_VARIABLES_SOURCE,
    trajectories: [
      { fileName: "NewPath.traj", document: newTrajectory("NewPath") }
    ]
  };
}

async function prepareUnsaved(): Promise<boolean> {
  if (projectSession.currentLocation || !projectSession.isDirty) return true;
  if (
    await ask("Save the current project first?", {
      title: "Choreo",
      kind: "warning"
    })
  ) {
    return saveProjectDialog();
  }
  return ask("Discard changes to the unsaved project?", {
    title: "Choreo",
    kind: "warning"
  });
}
function withoutUndo(callback: any) {
  doc.history.withoutUndo(callback);
}
function startGroup(callback: any) {
  doc.history.startGroup(callback);
}
function stopGroup() {
  doc.history.stopGroup();
}
let setupPromise: Promise<void> | undefined;

export function setup(): Promise<void> {
  if (setupPromise) return setupPromise;
  doc.history.clear();
  setupPromise = setupEventListeners()
    .then(() => newProject(false))
    .then(() => uiState.updateWindowTitle())
    .then(() => openProjectFile())
    .catch((error: unknown) => {
      toast.error(`Could not initialize the project: ${String(error)}`);
    });
  return setupPromise;
}

// opens the last Choreo file saved in LocalStorage, if it exists
export async function openProjectFile() {
  const lastOpenedFileEventPayload = localStorage.getItem(
    LocalStorageKeys.LAST_OPENED_FILE_LOCATION
  );
  const cliRequestedProject = await Commands.requestedProject();

  if (cliRequestedProject) {
    const fileDirectory: OpenFilePayload = cliRequestedProject;
    const filePath = fileDirectory.dir + path.sep() + fileDirectory.name;
    tracing.info(`Attempting to open: ${filePath}`);
    return openProject(fileDirectory).catch((err) => {
      tracing.error(
        `Failed to open cli requested Choreo file '${fileDirectory.name}': ${err}`
      );
      toast.error(
        `Failed to open cli requested Choreo file '${fileDirectory.name}': ${err}`
      );
    });
  } else if (lastOpenedFileEventPayload) {
    const fileDirectory: OpenFilePayload = JSON.parse(
      lastOpenedFileEventPayload
    );
    const filePath = fileDirectory.dir + path.sep() + fileDirectory.name;
    tracing.info(`Attempting to open: ${filePath}`);
    return openProject(fileDirectory).catch((err) => {
      tracing.error(
        `Failed to open last Choreo file '${fileDirectory.name}': ${err}`
      );
      toast.error(
        `Failed to open last Choreo file '${fileDirectory.name}': ${err}`
      );
    });
  }
}

export async function setupEventListeners() {
  window.addEventListener("contextmenu", (e) => e.preventDefault());
  window.addEventListener("copy", (e) => {
    const selection = document.getSelection();
    // Sometimes clicking away from a text input with selection retains that input element as
    // doc.getSelection()'s focusNode, but sets the actual selection range to ''
    if (selection?.focusNode === null || selection?.toString() === "") {
      if (doc.isSidebarWaypointSelected) {
        (doc.selectedSidebarItem as IHolonomicWaypointStore).copyToClipboard(e);
      }
      e.preventDefault();
    }
  });

  window.addEventListener("paste", (e) => {
    const evt = e as ClipboardEvent;
    const content = evt.clipboardData?.getData("text/plain");
    if (content === undefined) {
      return;
    }
    const activePath = doc.pathlist.activePath;
    const pathSnapshot = getSnapshot(activePath);
    try {
      const savedObject = JSON.parse(content);
      if (!Object.hasOwn(savedObject, "dataType")) return;
      if (savedObject.dataType === "choreo/waypoint") {
        let currentSelectedWaypointIdx = -1;
        if (doc.isSidebarWaypointSelected) {
          const idx = findUUIDIndex(
            (doc.selectedSidebarItem as IHolonomicWaypointStore).uuid,
            activePath.params.waypoints
          );
          if (idx != -1) {
            currentSelectedWaypointIdx = idx;
          }
        }
        doc.history.startGroup(() => {
          try {
            const newWaypoint = doc.pathlist.activePath.addWaypoint();
            newWaypoint.deserialize(savedObject);
            if (currentSelectedWaypointIdx != -1) {
              activePath.params.reorderWaypoint(
                activePath.params.waypoints.length - 1,
                currentSelectedWaypointIdx + 1
              );
            }
          } finally {
            doc.history.stopGroup();
          }
        });
      }
    } catch (err) {
      tracing.error("Error when pasting:", err);
      applySnapshot(activePath, pathSnapshot);
    }
  });

  // Save files on closing
  tauriWindow
    .getCurrentWindow()
    .onCloseRequested((event) => {
      event.preventDefault();
      void (async () => {
        if (projectSession.currentLocation) {
          if (projectSession.isDirty && !(await saveProject())) return;
        } else if (!(await prepareUnsaved())) {
          return;
        }
        await Commands.cancelAllV4();
        await tauriWindow.getCurrentWindow().destroy();
      })().catch((error: unknown) =>
        toast.error(`Could not close the project: ${String(error)}`)
      );
    })
    .then((unlisten: UnlistenFn) => {
      window.addEventListener("unload", () => {
        unlisten();
      });
    })
    .catch((error: unknown) =>
      toast.error(`Could not register the close handler: ${String(error)}`)
    );
  let autoSaveDebounce: ReturnType<typeof setTimeout> | undefined = undefined;
  const performAutoSave = () => {
    if (projectSession.currentLocation && projectSession.isDirty) {
      uiState.setProjectSavingState(SavingState.SAVING);
      void saveProject();
    }
  };
  const autoSaveUnlisten = reaction(
    () => doc.revision,
    () => {
      clearTimeout(autoSaveDebounce);
      autoSaveDebounce = setTimeout(performAutoSave, 250);
    }
  );
  const codegenCleanupUnlisten = reaction(
    () => ({
      session: doc.sessionRevision,
      root: doc.codegen.root,
      vars: doc.codegen.genVars,
      trajectories: doc.codegen.genTrajData
    }),
    (current, previous) => {
      const location = projectSession.currentLocation;
      if (!location || !previous.root || current.session !== previous.session) {
        return;
      }
      const rootChanged = previous.root !== current.root;
      const names = [
        ...(rootChanged || (previous.vars && !current.vars)
          ? ["ChoreoVars.java"]
          : []),
        ...(rootChanged || (previous.trajectories && !current.trajectories)
          ? ["ChoreoTraj.java"]
          : [])
      ];
      if (!names.length) return;
      const oldRoot = previous.root;
      void enqueueProjectOperation(async () => {
        if (doc.sessionRevision !== previous.session) return;
        if (
          projectSession.currentLocation?.root !== location.root ||
          projectSession.currentLocation?.fileName !== location.fileName
        ) {
          throw new Error(
            "The project changed before deleting generated files."
          );
        }
        await Commands.deleteJavaCodegen(oldRoot, names, location.root);
      }).catch((error: unknown) =>
        toast.error(`Could not delete generated Java files: ${String(error)}`)
      );
    }
  );
  const updateTitleUnlisten = reaction(
    () => uiState.projectName,
    () => {
      uiState.updateWindowTitle();
    }
  );
  window.addEventListener("unload", () => {
    hotkeys.unbind();
    ///openFileUnlisten();
    // fileOpenFromDirUnlisten();
    autoSaveUnlisten();
    codegenCleanupUnlisten();
    updateTitleUnlisten();
  });
  hotkeys("escape", () => {
    doc.setSelectedSidebarItem(undefined);
    uiState.setSelectedNavbarItem(-1);
  });
  hotkeys("ctrl+o,command+o", () => {
    openProjectSelectFeedback();
  });
  hotkeys("f5,ctrl+shift+r,ctrl+r", function (event, _handler) {
    event.preventDefault();
  });
  hotkeys("command+g,ctrl+g,g", () => {
    if (!doc.pathlist.activePath.ui.generating) {
      generateWithToastsAndExport(doc.pathlist.activePathUUID);
    }
  });
  hotkeys("command+z,ctrl+z", () => {
    doc.undo();
  });
  hotkeys("command+shift+z,ctrl+shift+z,ctrl+y", () => {
    doc.redo();
  });
  hotkeys("command+n,ctrl+n", { keydown: true }, () => {
    void newProjectSelectFeedback();
  });
  hotkeys("command+=,ctrl+=", () => {
    doc.zoomIn();
  });
  hotkeys("command+-,ctrl+-", () => {
    doc.zoomOut();
  });
  hotkeys("command+0,ctrl+0", () => {
    if (doc.pathlist.activePath.params.waypoints.length == 0) {
      toast.error("No waypoints to zoom to");
    } else {
      doc.zoomToFitWaypoints();
    }
  });
  const isRangeInput = (event: KeyboardEvent) =>
    event.target instanceof HTMLInputElement && event.target.type === "range";
  hotkeys("right,x", (event) => {
    if (isRangeInput(event)) return;
    const waypoints = doc.pathlist.activePath.params.waypoints;
    const selected = waypoints.find((w) => {
      return w.selected;
    });
    let i = waypoints.indexOf(selected ?? waypoints[0]);
    i++;
    if (i >= waypoints.length) {
      i = waypoints.length - 1;
    }
    select(waypoints[i]);
  });
  hotkeys("left,z", (event) => {
    if (isRangeInput(event)) return;
    const waypoints = doc.pathlist.activePath.params.waypoints;
    const selected = waypoints.find((w) => {
      return w.selected;
    });
    let i = waypoints.indexOf(selected ?? waypoints[0]);
    i--;
    if (i <= 0) {
      i = 0;
    }
    select(waypoints[i]);
  });
  // navbar keys
  for (let i = 0; i < 9; i++) {
    hotkeys((i + 1).toString(), () => {
      uiState.setSelectedNavbarItem(i);
    });
  }
  hotkeys("0", () => {
    uiState.setSelectedNavbarItem(9);
  });
  hotkeys("-", () => uiState.setSelectedNavbarItem(10));
  // set current waypoint type
  for (let i = 0; i < 4; i++) {
    hotkeys("shift+" + (i + 1), () => {
      const selected = getSelectedWaypoint();
      selected?.setType(i);
    });
  }
  hotkeys("delete,backspace,clear", () => {
    const selectedWaypoint = getSelectedWaypoint();
    if (selectedWaypoint) {
      doc.pathlist.activePath.params.deleteWaypoint(selectedWaypoint.uuid);
    }
    const selectedConstraint = getSelectedConstraint();
    if (selectedConstraint) {
      doc.pathlist.activePath.params.deleteConstraint(selectedConstraint.uuid);
    }
  });
}

export async function openProjectSelectFeedback() {
  if (!(await prepareUnsaved())) return;
  try {
    const file = await open({
      title: "Open a .chor file",
      multiple: false,
      filters: [{ name: "Choreo Document", extensions: ["chor"] }]
    });
    if (file === null) return;
    await openProject(
      { dir: await path.dirname(file), name: await path.basename(file) },
      true
    );
  } catch (error) {
    toast.error(`Failed to open Choreo file: ${String(error)}`);
  }
}

export async function openProject(
  projectPath: OpenFilePayload,
  discardUnsaved = false
) {
  const fileName = projectPath.name.toLowerCase().endsWith(".chor")
    ? projectPath.name
    : `${projectPath.name}.chor`;
  await enqueueProjectOperation(async () => {
    await projectSession.open(
      { root: projectPath.dir, fileName },
      discardUnsaved
    );
    uiState.setSaveFileDir(projectPath.dir);
    uiState.setProjectName(doc.project.name);
    uiState.setProjectSavingState(SavingState.SAVED);
    uiState.setProjectSavingTime(new Date());
    localStorage.setItem(
      LocalStorageKeys.LAST_OPENED_FILE_LOCATION,
      JSON.stringify({ dir: projectPath.dir, name: fileName })
    );
  });
}

export async function generateAndExport(uuid: string) {
  tracing.debug("generateAndExport", uuid);
  await doc.generatePath(uuid);
  await writeTrajectory(uuid);
}

export async function generateWithToastsAndExport(uuid: string) {
  tracing.debug("generateWithToastsAndExport", uuid);
  try {
    await doc.generatePath(uuid);
    await writeTrajectory(uuid);
    await genJavaFiles();
  } catch (error) {
    tracing.error("Could not generate trajectory:", error);
    toast.error(`Could not generate trajectory: ${String(error)}`);
  }
}

function getSelectedWaypoint() {
  const waypoints = doc.pathlist.activePath.params.waypoints;
  return waypoints.find((w) => {
    return w.selected;
  });
}
function getSelectedConstraint() {
  const constraints = doc.pathlist.activePath.params.constraints;
  return constraints.find((c) => {
    return c.selected;
  });
}

export async function newProjectSelectFeedback() {
  try {
    if (!(await prepareUnsaved())) return;
    await newProject(true, true);
  } catch (error) {
    tracing.error(error);
    toast.error(`Could not create a new project: ${String(error)}`);
  }
}

export async function newProject(
  promptForCodegen: boolean = true,
  discardUnsaved = false
) {
  await enqueueProjectOperation(async () => {
    await projectSession.startNew(freshDocument(), discardUnsaved);
    applySnapshot(uiState, {
      settingsTab: 0,
      layers: ViewLayerDefaults,
      projectSavingState: SavingState.NO_LOCATION
    });
    uiState.loadPathGradientFromLocalStorage();
    uiState.setProjectSavingTime(new Date());
  });
  if (!promptForCodegen) {
    return;
  }
  const msg =
    doc.codegen.root != null
      ? `
    Change the folder in which Java file generation occurs?
    (Do this if you're switching to a new codebase)
    `
      : `
    Choreo can generate Java files (more information: https://choreo.autos/usage/editing-paths/).
    Select a folder to enable this feature?
    `;
  if (await ask(msg, { title: "Choreo", kind: "warning" })) {
    await codeGenDialog();
  }
}
export function select(item: SelectableItemTypes) {
  doc.setSelectedSidebarItem(item);
}
export function hover(item: SelectableItemTypes) {
  doc.setHoveredSidebarItem(item);
}

export async function canSave(): Promise<boolean> {
  return projectSession.currentLocation !== null;
}

export async function renamePath(uuid: string, newName: string) {
  const trajectory = doc.pathlist.paths.get(uuid);
  if (!trajectory) throw new Error("Trajectory no longer exists");
  const issue = doc.pathlist.validateName(newName, uuid);
  if (issue) throw new Error(issue.uiMessage);
  trajectory.setName(newName);
}

export async function deletePath(uuid: string) {
  if (!doc.pathlist.paths.has(uuid)) {
    throw new Error("Trajectory no longer exists");
  }
  doc.pathlist.deletePath(uuid);
}

export async function writeTrajectory(uuid: string) {
  if (!doc.pathlist.paths.has(uuid)) {
    throw new Error(`Unknown trajectory UUID: ${uuid}`);
  }
  if (projectSession.currentLocation && !(await saveProject())) {
    throw new Error("Could not save the project");
  }
}

export async function writeActiveTrajectory() {
  return await writeTrajectory(doc.pathlist.activePathUUID);
}

export async function writeAllTrajectories() {
  if (projectSession.currentLocation && !(await saveProject())) {
    throw new Error("Could not save all trajectories");
  }
}

export async function saveProject(): Promise<boolean> {
  const saved = await enqueueProjectOperation(async () => {
    if (!projectSession.currentLocation) {
      uiState.setProjectSavingState(SavingState.NO_LOCATION);
      return false;
    }
    uiState.setProjectSavingState(SavingState.SAVING);
    doc.pathlist.paths.forEach((path) =>
      path.ui.setSavingState(SavingState.SAVING)
    );
    try {
      await projectSession.save();
      uiState.setProjectSavingState(SavingState.SAVED);
      uiState.setProjectSavingTime(new Date());
      doc.pathlist.paths.forEach((path) =>
        path.ui.setSavingState(SavingState.SAVED)
      );
      return true;
    } catch (error) {
      uiState.setProjectSavingState(SavingState.ERROR);
      doc.pathlist.paths.forEach((path) =>
        path.ui.setSavingState(SavingState.ERROR)
      );
      toast.error(`Project save failed: ${String(error)}`);
      return false;
    }
  });
  if (saved) {
    void genJavaFiles().catch((error: unknown) =>
      toast.error(`Java code generation failed: ${String(error)}`)
    );
  }
  return saved;
}

let codegenAbort: AbortController | undefined;

export async function genJavaFiles() {
  const location = projectSession.currentLocation;
  const config = doc.project.codegen;
  if (!location || !config || projectSession.isDirty) return;
  if (config.language !== "Java") {
    toast.warn(`${config.language} code generation is not supported.`);
    return;
  }
  codegenAbort?.abort();
  const abort = new AbortController();
  codegenAbort = abort;
  const session = doc.sessionRevision;
  const revision = doc.revision;
  const contents = structuredClone(doc.contents);
  const expressions = currentExpressions();
  const ensureCurrent = () => {
    abort.signal.throwIfAborted();
    if (
      doc.sessionRevision !== session ||
      doc.revision !== revision ||
      projectSession.isDirty ||
      projectSession.currentLocation?.root !== location.root ||
      projectSession.currentLocation?.fileName !== location.fileName
    ) {
      throw new Error("Project changed while generating Java.");
    }
  };
  try {
    validateJavaSettings(config);
    const warnings: string[] = [];
    let generateVariables = config.genVars;
    if (generateVariables) {
      if (!expressions?.published || !expressions.documentClient) {
        generateVariables = false;
        warnings.push(
          "Variables are invalid or unavailable; previous ChoreoVars.java is stale."
        );
      } else {
        try {
          await expressions.documentClient.evaluateConfig(abort.signal);
          ensureCurrent();
        } catch (error) {
          ensureCurrent();
          generateVariables = false;
          warnings.push(
            `Robot configuration is invalid; previous ChoreoVars.java is stale: ${String(error)}`
          );
        }
      }
    }
    const paths = [];
    if (config.genTrajData) {
      for (const { document: trajectory } of contents.trajectories) {
        let fresh: boolean | null = null;
        if (
          trajectory.output &&
          trajectory.snapshot &&
          trajectory.config &&
          expressions?.published &&
          expressions.documentClient
        ) {
          try {
            const evaluated = await expressions.documentClient.evaluateMotion(
              trajectory,
              abort.signal
            );
            ensureCurrent();
            fresh = sameGenerationInputs(
              {
                config: trajectory.config,
                trajectory: { ...trajectory, params: trajectory.snapshot }
              },
              evaluated
            );
          } catch (error) {
            ensureCurrent();
            warnings.push(
              `${trajectory.name}: freshness unavailable: ${String(error)}`
            );
          }
        }
        paths.push({ document: trajectory, fresh });
      }
    }
    const files: Record<string, string> = {};
    for (const kind of ["variables", "trajectories"] as const) {
      if (
        (kind === "variables" && !generateVariables) ||
        (kind === "trajectories" && !config.genTrajData)
      ) {
        continue;
      }
      try {
        const result = await generateJavaFiles(
          {
            ...config,
            genVars: kind === "variables",
            genTrajData: kind === "trajectories"
          },
          contents.variablesSource,
          paths,
          expressions?.client ?? null,
          abort.signal,
          ensureCurrent
        );
        Object.assign(files, result.files);
        warnings.push(...result.warnings);
      } catch (error) {
        ensureCurrent();
        warnings.push(`Java ${kind} were not updated: ${String(error)}`);
      }
    }
    await enqueueProjectOperation(async () => {
      ensureCurrent();
      await Commands.writeJavaCodegen(config.root, files, location.root);
    });
    ensureCurrent();
    if (warnings.length) toast.warn(warnings.join("\n"));
  } catch (error) {
    if (!abort.signal.aborted) throw error;
  } finally {
    if (codegenAbort === abort) codegenAbort = undefined;
  }
}

export async function codeGenDialog() {
  if (!projectSession.currentLocation && !(await saveProjectDialog())) return;
  const location = projectSession.currentLocation;
  if (!location) throw new Error("Save the project before choosing a folder");
  const revision = doc.revision;
  const session = doc.sessionRevision;
  const selected = await open({
    title: "Choose Folder for Generated Files",
    directory: true,
    multiple: false
  });
  if (selected === null) return;
  const from = await path.normalize(location.root);
  const to = await path.normalize(selected);
  if (
    projectSession.currentLocation?.root !== location.root ||
    projectSession.currentLocation?.fileName !== location.fileName ||
    doc.sessionRevision !== session ||
    doc.revision !== revision
  ) {
    throw new Error("The project changed while choosing the output folder.");
  }
  const relative = projectRelativePath(from, to, path.sep());
  doc.history.startGroup(() => {
    try {
      doc.codegen.setLanguage("Java");
      doc.codegen.setRoot(relative);
    } finally {
      doc.history.stopGroup();
    }
  });
  if (!(await saveProject())) {
    throw new Error("Could not save Java code generation settings");
  }
  toast.success("Choreo code generation was enabled.");
}

export async function saveProjectDialog() {
  const filePath = await save({
    title: "Save Document",
    filters: [
      {
        name: "Choreo Document",
        extensions: ["chor"]
      }
    ]
  });
  if (filePath === null) {
    return false;
  }
  const dir = await path.dirname(filePath);
  const fileName = await path.basename(filePath);
  const name = fileName.replace(/\.chor$/i, "");
  try {
    await enqueueProjectOperation(async () => {
      uiState.setProjectSavingState(SavingState.SAVING);
      await projectSession.saveAs({ root: dir, fileName });
      doc.setName(name);
      if (projectSession.isDirty) await projectSession.save();
      uiState.setSaveFileDir(dir);
      uiState.setProjectName(name);
      uiState.setProjectSavingState(SavingState.SAVED);
      uiState.setProjectSavingTime(new Date());
      localStorage.setItem(
        LocalStorageKeys.LAST_OPENED_FILE_LOCATION,
        JSON.stringify({ dir, name: fileName })
      );
    });
  } catch (error) {
    const location = projectSession.currentLocation;
    uiState.setSaveFileDir(location?.root);
    uiState.setProjectName(location ? doc.project.name : undefined);
    uiState.setProjectSavingState(SavingState.ERROR);
    toast.error(`Could not change save location: ${String(error)}`);
    return false;
  }
  void genJavaFiles().catch((error: unknown) =>
    toast.error(`Java code generation failed: ${String(error)}`)
  );
  toast.success(`Saved ${name}. Future changes will now be auto-saved.`);
  return true;
}

export async function openDiagnosticZipWithInfo() {
  const contents = structuredClone(doc.contents);
  await Commands.openV4DiagnosticZip(
    contents.project,
    contents.trajectories.map((entry) => entry.document),
    contents.variablesSource
  );
}
