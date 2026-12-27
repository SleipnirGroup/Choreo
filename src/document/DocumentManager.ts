import { path, window as tauriWindow } from "@tauri-apps/api";
import { ask, save } from "@tauri-apps/plugin-dialog";
import { TauriEvent, UnlistenFn } from "@tauri-apps/api/event";
import { DocumentStore, SelectableItemTypes } from "./DocumentModel";

import hotkeys from "hotkeys-js";
import { getDebugName, IReactionDisposer, reaction } from "mobx";
import {
  applySnapshot,
  castToSnapshot,
  getSnapshot,
  walk
} from "mobx-state-tree";
import { toast, ToastContentProps } from "react-toastify";
import LocalStorageKeys from "../util/LocalStorageKeys";
import { safeGetIdentifier } from "../util/mobxutils";
import {
  Command,
  EventMarker,
  GroupCommand,
  NamedCommand,
  Project,
  Trajectory,
  WaitCommand,
  type Expr,
  type RobotConfig,
  type Waypoint
} from "./schema/DocumentTypes";
import {
  CommandStore,
  ICommandStore,
  commandIsGroup,
  commandIsNamed,
  commandIsWait
} from "./CommandStore";
import {
  ConstraintDataObjects,
  IConstraintDataStore,
  defineCreateConstraintData
} from "./ConstraintDataStore";
import {
  ConstraintDefinitions,
  ConstraintKey,
  DataMap
} from "./ConstraintDefinitions";
import {
  ConstraintStore,
  IConstraintStore,
  IWaypointScope
} from "./ConstraintStore";
import { EventMarkerStore, IEventMarkerStore } from "./EventMarkerStore";
import { IExpressionStore, IVariables, variables } from "./ExpressionStore";
import {
  IHolonomicWaypointStore,
  HolonomicWaypointStore as WaypointStore
} from "./HolonomicWaypointStore";
import {
  EXPR_DEFAULTS,
  IRobotConfigStore,
  RobotConfigStore
} from "./RobotConfigStore";
import { ViewLayerDefaults } from "./UIData";
import { SavingState, UIStateStore } from "./UIStateStore";
import { findUUIDIndex } from "./path/utils";
import { ChoreoError, Commands } from "./tauriCommands";
import { tracing } from "./tauriTracing";

const TRAJ_DATA_FILENAME = "ChoreoTraj";
const VARS_FILENAME = "ChoreoVars";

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
  data: Partial<DataMap[K]["props"]>
) => IConstraintDataStore<K>;

type ConstraintDataConstructors = {
  [key in ConstraintKey]: ConstraintDataConstructor<key>;
};
export type EnvConstructors = {
  RobotConfigStore: (config: RobotConfig<Expr>) => IRobotConfigStore;
  WaypointStore: (config: Waypoint<Expr>) => IHolonomicWaypointStore;
  CommandStore: (
    command: Command &
      (
        | {
            data: WaitCommand["data"] &
              GroupCommand["data"] &
              NamedCommand["data"];
          }
        | object
      )
  ) => ICommandStore;
  EventMarkerStore: (marker: EventMarker) => IEventMarkerStore;
  ConstraintData: ConstraintDataConstructors;
  ConstraintStore: <K extends ConstraintKey>(
    type: K,
    data: Partial<DataMap[K]["props"]>,
    enabled: boolean,
    from: IWaypointScope,
    to?: IWaypointScope,
    uuid?: string
  ) => IConstraintStore;
};
function getConstructors(vars: () => IVariables): EnvConstructors {
  function createCommandStore(command: Command): ICommandStore {
    return CommandStore.create({
      type: command?.type ?? "none",
      name: commandIsNamed(command) ? command.data.name : "",
      commands: commandIsGroup(command)
        ? command.data.commands.map((c) => createCommandStore(c))
        : [],
      time: vars().createExpression(
        commandIsWait(command) ? command.data.waitTime : 0,
        "Time"
      ),
      uuid: crypto.randomUUID()
    });
  }

  const keys = Object.keys(ConstraintDefinitions) as ConstraintKey[];
  const constraintDataConstructors = Object.fromEntries(
    keys.map(
      <K extends ConstraintKey>(key: K) =>
        [
          key,
          defineCreateConstraintData(key, ConstraintDefinitions[key], vars)
        ] as [
          K,
          (
            data: Partial<DataMap[K]["props"]>
          ) => (typeof ConstraintDataObjects)[K]["Type"]
        ]
    )
  ) as ConstraintDataConstructors;

  return {
    RobotConfigStore: (config: RobotConfig<Expr>) => {
      return RobotConfigStore.create({
        mass: vars().createExpression(config.mass, "Mass"),
        inertia: vars().createExpression(config.inertia, "MoI"),
        tmax: vars().createExpression(config.tmax, "Torque"),
        cof: vars().createExpression(config.cof, "Number"),
        vmax: vars().createExpression(config.vmax, "AngVel"),
        gearing: vars().createExpression(config.gearing, "Number"),
        radius: vars().createExpression(config.radius, "Length"),
        bumper: {
          front: vars().createExpression(config.bumper.front, "Length"),
          side: vars().createExpression(config.bumper.side, "Length"),
          back: vars().createExpression(config.bumper.back, "Length")
        },
        frontLeft: {
          x: vars().createExpression(config.frontLeft.x, "Length"),
          y: vars().createExpression(config.frontLeft.y, "Length")
        },
        backLeft: {
          x: vars().createExpression(config.backLeft.x, "Length"),
          y: vars().createExpression(config.backLeft.y, "Length")
        },
        differentialTrackWidth: vars().createExpression(
          config.differentialTrackWidth,
          "Length"
        ),
        identifier: crypto.randomUUID()
      });
    },
    WaypointStore: (waypoint: Waypoint<Expr>) => {
      const w = WaypointStore.create({
        ...waypoint,
        x: vars().createExpression(waypoint.x, "Length"),
        y: vars().createExpression(waypoint.y, "Length"),
        heading: vars().createExpression(waypoint.heading, "Angle"),
        uuid: waypoint.uuid
      });
      return w;
    },
    CommandStore: createCommandStore,
    EventMarkerStore: (marker: EventMarker): IEventMarkerStore => {
      const m = EventMarkerStore.create({
        name: marker.name,
        from: {
          uuid: crypto.randomUUID(),

          target: undefined,
          targetTimestamp: marker.from.targetTimestamp ?? undefined,
          offset: vars().createExpression(marker.from.offset, "Time")
        },
        event: createCommandStore(marker.event),
        uuid: crypto.randomUUID()
      });
      return m;
    },
    ConstraintData: constraintDataConstructors,
    ConstraintStore: <K extends ConstraintKey>(
      type: K,
      data: Partial<DataMap[K]["props"]>,
      enabled: boolean,
      from: IWaypointScope,
      to?: IWaypointScope,
      uuid?: string
    ) => {
      const store = ConstraintStore.create({
        from,
        to,
        uuid: uuid ?? crypto.randomUUID(),
        //@ts-expect-error more constraint stuff not quite working
        data: constraintDataConstructors[type](data),
        enabled
      });
      store.data.deserPartial(data);
      return store;
    }
  };
}

const env = {
  getConfigSnapshot: () => doc.robotConfig.snapshot,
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
  vars: () => doc.variables,
  renameVariable: renameVariable,
  exporter: (uuid: string) => writeTrajectory(uuid),
  create: getConstructors(() => doc.variables)
};
export type Env = typeof env;
export const doc = DocumentStore.create(
  {
    robotConfig: getConstructors(() => variables).RobotConfigStore(
      EXPR_DEFAULTS
    ),
    type: "Swerve",
    pathlist: {
      defaultPath: undefined
    },
    name: "Untitled",
    variables: castToSnapshot(variables),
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
function withoutUndo(callback: any) {
  doc.history.withoutUndo(callback);
}
function startGroup(callback: any) {
  doc.history.startGroup(callback);
}
function stopGroup() {
  doc.history.stopGroup();
}
function renameVariable(find: string, replace: string) {
  walk(doc, (node) => {
    if (getDebugName(node) === "ExpressionStore") {
      (node as IExpressionStore).findReplaceVariable(find, replace);
    }
  });
}

async function removeCodegenFile(name: string) {
  if (!doc.codegen.root) {
    return;
  }
  const deployRoot = await Commands.getDeployRoot();
  const dir = await path.join(deployRoot, doc.codegen.root);
  await Commands.deleteJavaFile(dir + "/" + name + ".java");
}

let pathNamesReactionDisposer: IReactionDisposer | null = null;

function startPathNamesReaction() {
  pathNamesReactionDisposer = reaction(
    () => doc.pathlist.pathNames,
    () =>
      toast.promise(genJavaFiles(), {
        error: "Error updating generated java files."
      })
  );
}

export function setup() {
  doc.history.clear();
  setupEventListeners()
    .then(() => newProject(false))
    .then(() => uiState.updateWindowTitle())
    .then(() => openProjectFile())
    .then(() => {
      reaction(
        () => !doc.codegen.genVars,
        (removeFile) => {
          if (removeFile) {
            removeCodegenFile(VARS_FILENAME);
          }
        }
      );
      reaction(
        () => !doc.codegen.genTrajData,
        (removeFile) => {
          if (removeFile) {
            removeCodegenFile(TRAJ_DATA_FILENAME);
          }
        }
      );
    });
}
setup();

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
    .listen(TauriEvent.WINDOW_CLOSE_REQUESTED, async () => {
      if (uiState.hasSaveLocation) {
        try {
          await flushCurrentProject();
        } catch (error) {
          tracing.error(error);
          toast.error(`Could not save before closing: ${String(error)}`);
          return;
        }
      } else {
        if (
          await ask("Save project?", {
            title: "Choreo",
            kind: "warning"
          })
        ) {
          if (!(await saveProjectDialog())) {
            return;
          }
        }
      }
      await tauriWindow.getCurrentWindow().destroy();
    })
    .then((unlisten: UnlistenFn) => {
      window.addEventListener("unload", () => {
        unlisten();
      });
    });
  let autoSaveDebounce: ReturnType<typeof setTimeout> | undefined = undefined;
  const performAutoSave = () => {
    if (uiState.hasSaveLocation) {
      uiState.setProjectSavingState(SavingState.SAVING);
      saveProject();
    }
  };
  const autoSaveUnlisten = reaction(
    () => doc.serializeChor(),
    () => {
      clearTimeout(autoSaveDebounce);
      autoSaveDebounce = setTimeout(performAutoSave, 50);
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
    updateTitleUnlisten();
  });
  hotkeys.unbind();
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
  hotkeys("right,x", () => {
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
  hotkeys("left,z", () => {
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
  // nudge selected waypoint
  hotkeys("d,shift+d", () => {
    const selected = getSelectedWaypoint();
    if (selected !== undefined) {
      const delta = hotkeys.shift ? 0.5 : 0.1;
      selected.x.set(selected.x.value + delta);
    }
  });
  hotkeys("a,shift+a", () => {
    const selected = getSelectedWaypoint();
    if (selected !== undefined) {
      const delta = hotkeys.shift ? 0.5 : 0.1;
      selected.x.set(selected.x.value - delta);
    }
  });
  hotkeys("w,shift+w", () => {
    const selected = getSelectedWaypoint();
    if (selected !== undefined) {
      const delta = hotkeys.shift ? 0.5 : 0.1;
      selected.y.set(selected.y.value + delta);
    }
  });
  hotkeys("s,shift+s", () => {
    const selected = getSelectedWaypoint();
    if (selected !== undefined) {
      const delta = hotkeys.shift ? 0.5 : 0.1;
      selected.y.set(selected.y.value - delta);
    }
  });
  hotkeys("q,shift+q", () => {
    const selected = getSelectedWaypoint();
    if (selected !== undefined) {
      const delta = hotkeys.shift ? Math.PI / 4 : Math.PI / 16;
      const newHeading = selected.heading.value + delta;
      selected.heading.set(newHeading);
    }
  });
  hotkeys("e,shift+e", () => {
    const selected = getSelectedWaypoint();
    if (selected !== undefined) {
      const delta = hotkeys.shift ? -Math.PI / 4 : -Math.PI / 16;
      const newHeading = selected.heading.value + delta;
      selected.heading.set(newHeading);
    }
  });
  hotkeys("f", () => {
    const selected = getSelectedWaypoint();
    if (selected) {
      const newWaypoint = doc.pathlist.activePath.addWaypoint();
      newWaypoint.x.set(selected.x.value);
      newWaypoint.y.set(selected.y.value);
      newWaypoint.heading.set(selected.heading.value);
      select(newWaypoint);
    } else {
      const newWaypoint = doc.pathlist.activePath.addWaypoint();
      newWaypoint.x.set(0);
      newWaypoint.y.set(0);
      newWaypoint.heading.set(0);
      select(newWaypoint);
    }
  });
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
  if (
    !uiState.hasSaveLocation &&
    (await ask("Do you want to save this project first?", {
      title: "Choreo",
      kind: "warning"
    }))
  ) {
    if (!(await saveProjectDialog())) return;
  }
  await Commands.openProjectDialog().then((filepath) =>
    openProject(filepath).catch((err) => {
      tracing.error(`Failed to open Choreo file '${filepath.name}': ${err}`);
      toast.error(`Failed to open Choreo file '${filepath.name}': ${err}`);
    })
  );
}

export async function openProject(projectPath: OpenFilePayload) {
  await flushCurrentProject();
  const originalFingerprint = projectFingerprint();
  // Capture the state prior to the deserialization
  const originalRoot = await Commands.getDeployRoot();
  if (projectFingerprint() !== originalFingerprint) {
    throw new Error("The project changed while opening. Please try again.");
  }
  const originalSnapshot = getSnapshot(doc);
  const originalUiState = getSnapshot(uiState);
  const originalHistory = getSnapshot(doc.history);
  const originalLastOpenedItem = localStorage.getItem(
    LocalStorageKeys.LAST_OPENED_FILE_LOCATION
  );
  let modified = false;
  try {
    const dir = projectPath.dir;
    const name = projectPath.name.split(".")[0];
    let project: Project | undefined = undefined;
    const trajectories: Trajectory[] = [];
    await Commands.cancelAll();
    await Commands.setDeployRoot(dir);
    let readProjectError = undefined;
    let readAllTrajectoryError = undefined;
    // We have to wait for both to complete before cleaning up, because we can't cancel them.
    // For example if readProject errors, cleanup will reset the deploy root before
    // readAllTrajectory is done using it.
    await Promise.allSettled([
      Commands.readProject(name)
        .then((p) => (project = p))
        .catch((e) => (readProjectError = e)),
      Commands.readAllTrajectory()
        .then((paths) =>
          paths.forEach((path) => {
            trajectories.push(path);
          })
        )
        .catch((e) => (readAllTrajectoryError = e))
    ]);
    if (readProjectError) {
      throw readProjectError;
    }
    if (readAllTrajectoryError) {
      throw readAllTrajectoryError;
    }

    if (project === undefined) {
      throw "Internal error. Check console logs.";
    }
    if (projectFingerprint() !== originalFingerprint) {
      throw new Error("The project changed while opening. Please try again.");
    }
    modified = true;
    doc.deserializeChor(project);
    pathNamesReactionDisposer?.(); // prevents the reaction from triggering for every addPath()
    doc.pathlist.deleteAll();
    trajectories.forEach((trajectory) => {
      doc.pathlist.addPath(trajectory.name, true, trajectory);
    });
    startPathNamesReaction();
    uiState.setSaveFileDir(dir);
    uiState.setProjectName(name);
    localStorage.setItem(
      LocalStorageKeys.LAST_OPENED_FILE_LOCATION,
      JSON.stringify({ dir, name })
    );
    doc.history.clear();
    uiState.setProjectSavingState(SavingState.SAVED);
    uiState.setProjectSavingTime(new Date());
  } catch (e) {
    await Commands.setDeployRoot(originalRoot);
    if (modified) {
      if (originalLastOpenedItem != null) {
        localStorage.setItem(
          LocalStorageKeys.LAST_OPENED_FILE_LOCATION,
          originalLastOpenedItem
        );
      } else {
        localStorage.removeItem(LocalStorageKeys.LAST_OPENED_FILE_LOCATION);
      }
      applySnapshot(doc, originalSnapshot);
      applySnapshot(uiState, originalUiState);
      applySnapshot(doc.history, originalHistory);
    }
    throw e;
  }
}

export async function generateAndExport(uuid: string) {
  tracing.debug("generateAndExport", uuid);
  await doc.generatePath(uuid);
  await writeTrajectory(uuid);
}

export async function generateWithToastsAndExport(uuid: string) {
  tracing.debug("generateWithToastsAndExport", uuid);

  await doc.generatePathWithToasts(uuid);
  await toast.promise(writeTrajectory(uuid), {
    error: {
      render(toastProps) {
        tracing.error(toastProps.data);
        return `Couldn't export trajectory: ${toastProps.data as string[]}`;
      }
    }
  });
  await genJavaFiles();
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
    if (
      !uiState.hasSaveLocation &&
      (await ask("Do you want to save this project first?", {
        title: "Choreo",
        kind: "warning"
      })) &&
      !(await saveProjectDialog())
    ) {
      return;
    }
    await newProject();
  } catch (error) {
    tracing.error(error);
    toast.error(`Could not create a new project: ${String(error)}`);
  }
}

export async function newProject(promptForCodegen: boolean = true) {
  await flushCurrentProject();
  const originalFingerprint = projectFingerprint();
  const originalRoot = await Commands.getDeployRoot();
  const newChor = await Commands.defaultProject();
  if (projectFingerprint() !== originalFingerprint) {
    throw new Error("The project changed while opening. Please try again.");
  }
  await Commands.setDeployRoot("");
  if (projectFingerprint() !== originalFingerprint) {
    await Commands.setDeployRoot(originalRoot);
    throw new Error("The project changed while opening. Please try again.");
  }
  applySnapshot(uiState, {
    settingsTab: 0,
    layers: ViewLayerDefaults,
    projectSavingState: SavingState.NO_LOCATION
  });
  doc.deserializeChor(newChor);
  uiState.loadPathGradientFromLocalStorage();
  doc.pathlist.deleteAll();
  doc.pathlist.addPath("NewPath");
  uiState.setProjectSavingState(SavingState.NO_LOCATION);
  uiState.setProjectSavingTime(new Date());
  doc.history.clear();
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
  return (await Commands.getDeployRoot()).length > 0;
}

export async function renamePath(uuid: string, newName: string) {
  if (uiState.hasSaveLocation) {
    const trajectory = doc.pathlist.paths.get(uuid);
    if (trajectory) {
      tracing.debug("renamePath", uuid, "to", newName);
      await Commands.renameTrajectory(trajectory.serialize, newName)
        .finally(() => doc.pathlist.paths.get(uuid)?.setName(newName))
        .catch(tracing.error);
    }
  } else {
    doc.pathlist.paths.get(uuid)?.setName(newName);
  }
}

export async function deletePath(uuid: string) {
  const expectedRoot = uiState.projectDir;
  if (uiState.hasSaveLocation && expectedRoot !== undefined) {
    const trajectory = doc.pathlist.paths.get(uuid);
    if (trajectory) {
      try {
        await Commands.deleteTrajectory(trajectory.serialize, expectedRoot);
      } catch (error) {
        tracing.error(error);
        const detail =
          typeof error === "object" && error !== null && "content" in error
            ? String(error.content)
            : String(error);
        toast.error(`Could not delete trajectory: ${detail}`);
        return;
      }
      doc.pathlist.deletePath(uuid);
    }
  } else {
    doc.pathlist.deletePath(uuid);
  }
}

export async function writeTrajectory(uuid: string) {
  const expectedRoot = uiState.projectDir;
  if (expectedRoot !== undefined) {
    const trajectory = doc.pathlist.paths.get(uuid);
    if (trajectory === undefined) {
      throw `Tried to export trajectory with unknown uuid ${uuid}`;
    }
    await Commands.writeTrajectory(trajectory.serialize, expectedRoot);
  } else {
    tracing.warn("Can't save trajectory, skipping");
  }
}

export async function writeActiveTrajectory() {
  return await writeTrajectory(doc.pathlist.activePathUUID);
}

export async function writeAllTrajectories() {
  if (uiState.hasSaveLocation) {
    const promises = doc.pathlist.pathUUIDs.map((uuid) =>
      writeTrajectory(uuid)
    );
    const pathNames = doc.pathlist.pathNames;
    const results = await Promise.allSettled(promises);
    const failures: unknown[] = [];
    results.forEach((result, i) => {
      if (result.status === "rejected") {
        tracing.error(pathNames[i], ":", result.reason);
        failures.push(result.reason);
      }
    });
    if (failures.length > 0) {
      throw new AggregateError(failures, "Could not save all trajectories");
    }
  }
}

function projectFingerprint(): string {
  return JSON.stringify({
    project: doc.serializeChor(),
    paths: [...doc.pathlist.paths.values()].map((path) => ({
      uuid: path.uuid,
      trajectory: path.serialize
    }))
  });
}

async function flushCurrentProject(): Promise<void> {
  if (!uiState.hasSaveLocation) return;
  const before = projectFingerprint();
  if (!(await saveProject())) {
    throw new Error("Could not save the project before switching.");
  }
  await writeAllTrajectories();
  if (projectFingerprint() !== before) {
    throw new Error("The project changed while saving. Please try again.");
  }
}

export async function saveProject(): Promise<boolean> {
  const expectedRoot = uiState.projectDir;
  if (expectedRoot !== undefined) {
    const project = doc.serializeChor();
    const savedSnapshot = JSON.stringify(project);
    const isCurrent = () =>
      uiState.projectDir === expectedRoot &&
      JSON.stringify(doc.serializeChor()) === savedSnapshot;
    try {
      const save = async () => {
        await Commands.writeProject(project, expectedRoot);
        if (isCurrent()) await genJavaFiles();
      };
      await toast.promise(save(), {
        error: {
          render(toastProps: ToastContentProps<unknown>) {
            const error = toastProps.data;
            const detail =
              typeof error === "object" && error !== null && "content" in error
                ? String(error.content)
                : String(error);
            return `Project save failed: ${detail}`;
          }
        }
      });
      const current = isCurrent();
      if (current) {
        uiState.setProjectSavingState(SavingState.SAVED);
        uiState.setProjectSavingTime(new Date());
      }
      return current;
    } catch {
      if (isCurrent()) uiState.setProjectSavingState(SavingState.ERROR);
      return false;
    }
  } else {
    tracing.warn("Can't save project, skipping");
    uiState.setProjectSavingState(SavingState.NO_LOCATION);
    return false;
  }
}

export async function genJavaFiles() {
  if (!doc.codegen.root) return;
  const trajectories = [...doc.pathlist.paths.values()].map(
    (it) => it.serialize
  );
  const tasks = [];
  if (doc.codegen.genVars) {
    tasks.push(Commands.genVarsFile(doc.serializeChor()));
  }
  if (doc.codegen.genTrajData) {
    tasks.push(Commands.genTrajDataFile(doc.serializeChor(), trajectories));
  }
  await toast.promise(Promise.all(tasks), {
    error: {
      render(toastProps: ToastContentProps<ChoreoError>) {
        console.error(toastProps.data.content);
        return `Java files did not generate. Alert developers: (${toastProps.data!.type}) ${toastProps.data!.content}`;
      }
    }
  });
}

function getRelativePath(from: string, to: string): string {
  const fromParts = from.split(path.sep());
  const toParts = to.split(path.sep());
  let i = 0;
  while (
    i < fromParts.length &&
    i < toParts.length &&
    fromParts[i] === toParts[i]
  ) {
    i++;
  }
  const backSteps = fromParts.slice(i).map(() => "..");
  const forwardSteps = toParts.slice(i);
  return [...backSteps, ...forwardSteps].join(path.sep());
}

export async function codeGenDialog() {
  const newRoot = await Commands.selectCodegenFolder();
  await Promise.allSettled([
    removeCodegenFile(VARS_FILENAME),
    removeCodegenFile(TRAJ_DATA_FILENAME)
  ]);
  doc.codegen.setRoot(getRelativePath(await Commands.getDeployRoot(), newRoot));
  await saveProject();
  toast.success("Choreo code geneneration was enabled.");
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
  const name = (await path.basename(filePath)).split(".")[0];

  tracing.info("Saving to", dir, name);

  try {
    await flushCurrentProject();
    const originalFingerprint = projectFingerprint();
    const originalRoot = await Commands.getDeployRoot();
    if (projectFingerprint() !== originalFingerprint) {
      throw new Error("The project changed while saving. Please try again.");
    }
    await Commands.setDeployRoot(dir);
    if (projectFingerprint() !== originalFingerprint) {
      await Commands.setDeployRoot(originalRoot);
      throw new Error("The project changed while saving. Please try again.");
    }
  } catch (error) {
    tracing.error(error);
    toast.error(`Could not change save location: ${String(error)}`);
    return false;
  }

  localStorage.setItem(
    LocalStorageKeys.LAST_OPENED_FILE_LOCATION,
    JSON.stringify({ dir, name })
  );

  doc.setName(name);

  uiState.setSaveFileDir(dir);
  uiState.setProjectName(name);

  if (!(await saveProject())) return false;

  // save all trajectories
  const savedFingerprint = projectFingerprint();
  try {
    await writeAllTrajectories();
  } catch (error) {
    toast.error(`Could not save all trajectories: ${String(error)}`);
    return false;
  }
  if (projectFingerprint() !== savedFingerprint) {
    toast.error("The project changed while saving. Please try again.");
    return false;
  }

  toast.success(`Saved ${name}. Future changes will now be auto-saved.`);
  return true;
}

export async function openDiagnosticZipWithInfo() {
  const project = doc.serializeChor();
  const trajectories: Trajectory[] = [];
  doc.pathlist.paths.forEach((path) => {
    trajectories.push(path.serialize);
  });
  await Commands.openDiagnosticZip(project, trajectories);
}
