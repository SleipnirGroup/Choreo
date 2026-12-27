import {
  Instance,
  applySnapshot,
  getEnv,
  getParent,
  getSnapshot,
  onPatch,
  types
} from "mobx-state-tree";
import { UndoManager } from "mst-middlewares";
import { toast } from "react-toastify";
import type {
  ProjectFile,
  TrajectoryFile,
  RobotConfig as EvaluatedRobotConfig
} from "@choreo/document";
import { PROJECT_SCHEMA_VERSION as CURRENT_PROJECT_VERSION } from "@choreo/document";
import { SampleType, Trajectory } from "./schema/DocumentTypes";
import { ConstraintStore, IConstraintStore } from "./ConstraintStore";
import { EventMarkerStore, IEventMarkerStore } from "./EventMarkerStore";
import {
  HolonomicWaypointStore,
  IHolonomicWaypointStore
} from "./HolonomicWaypointStore";
import { PathListStore } from "./PathListStore";
import { Commands } from "./tauriCommands";
import { tracing } from "./tauriTracing";
import type { Env } from "./DocumentManager";
import { CodeGenStore } from "./CodeGenStore";
import { genJavaFiles } from "./DocumentManager";
import { DEFAULT_VARIABLES_SOURCE } from "./defaultVariables";
import type { DocumentContents } from "./DocumentFiles";

export type SelectableItemTypes =
  | ((IHolonomicWaypointStore | IConstraintStore | IEventMarkerStore) & {
      uuid: string;
    })
  | undefined;
export const SelectableItem = types.union(
  {
    dispatcher: (snapshot): any => {
      if (Object.hasOwn(snapshot, "name") && Object.hasOwn(snapshot, "from"))
        return EventMarkerStore;
      if (Object.hasOwn(snapshot, "from")) return ConstraintStore;
      return HolonomicWaypointStore;
    }
  },
  HolonomicWaypointStore,
  EventMarkerStore,
  ConstraintStore
);
function itemType(
  item: SelectableItemTypes
): "marker" | "constraint" | "waypoint" | undefined {
  if (item === undefined) {
    return undefined;
  }
  if (Object.hasOwn(item, "name")) {
    return "marker";
  }
  if (Object.hasOwn(item, "from")) {
    return "constraint";
  }
  if (Object.hasOwn(item, "fixTranslation")) {
    return "waypoint";
  }
  return undefined;
}
export const ISampleType = types.enumeration<SampleType>([
  "Swerve",
  "Differential"
]);

// When adding new fields, consult
// https://choreo.autos/contributing/schema-upgrade/
// to see all the places that change with every schema upgrade.
export const DocumentStore = types
  .model("DocumentStore", {
    name: types.string,
    uuid: types.optional(types.string, () => crypto.randomUUID()),
    fieldId: types.optional(types.string, "2026"),
    variablesFile: types.optional(types.string, "variables.chex"),
    variablesSource: types.optional(types.string, DEFAULT_VARIABLES_SOURCE),
    configCache: types.maybeNull(types.frozen<EvaluatedRobotConfig>()),
    type: ISampleType,
    pathlist: PathListStore,
    codegen: CodeGenStore,
    selectedSidebarItem: types.maybe(types.safeReference(SelectableItem)),
    hoveredSidebarItem: types.maybe(types.safeReference(SelectableItem))
  })
  .views((self) => ({
    get project(): ProjectFile {
      return {
        uuid: self.uuid,
        name: self.name,
        version: CURRENT_PROJECT_VERSION,
        fieldId: self.fieldId,
        variablesFile: self.variablesFile,
        config: self.configCache,
        codegen: self.codegen.fileConfig
      };
    },
    get trajectories() {
      return {
        get(uuid: string) {
          const path = self.pathlist.paths.get(uuid);
          return path ? { document: path.file } : undefined;
        }
      };
    },
    get contents() {
      return {
        project: this.project,
        variablesSource: self.variablesSource,
        trajectories: Array.from(self.pathlist.paths.values(), (path) => ({
          fileName: path.fileName,
          document: path.file
        }))
      };
    },
    selected(item: SelectableItemTypes) {
      return self.selectedSidebarItem?.uuid === item?.uuid;
    },
    hovered(item: SelectableItemTypes) {
      return self.hoveredSidebarItem?.uuid === item?.uuid;
    },
    get isSidebarMarkerSelected() {
      return itemType(self.selectedSidebarItem) === "marker";
    },
    get isSidebarConstraintSelected() {
      return itemType(self.selectedSidebarItem) === "constraint";
    },
    get isSidebarWaypointSelected() {
      return itemType(self.selectedSidebarItem) === "waypoint";
    },
    get isSidebarMarkerHovered() {
      return itemType(self.hoveredSidebarItem) === "marker";
    },
    get isSidebarConstraintHovered() {
      return itemType(self.hoveredSidebarItem) === "constraint";
    },
    get isSidebarWaypointHovered() {
      return itemType(self.hoveredSidebarItem) === "waypoint";
    },
    get hoveredWaypointIndex() {
      if (this.isSidebarWaypointHovered) {
        const pt = self.hoveredSidebarItem as IHolonomicWaypointStore;
        return getParent<IHolonomicWaypointStore[]>(pt).findIndex(
          (p) => p.uuid == pt.uuid
        );
      } else {
        return undefined;
      }
    }
  }))
  .volatile((self) => ({
    history: UndoManager.create({}, { targetStore: self }),
    revision: 0,
    variablesRevision: 0,
    sessionRevision: 0
  }))
  .actions((self) => {
    let batch:
      | {
          cancelled: boolean;
          active: Set<string>;
          checking: Set<string>;
          finished: Promise<void>;
          finish: () => void;
        }
      | undefined;
    return {
      setName(name: string) {
        self.name = name;
      },
      setVariablesSource(source: string) {
        self.variablesSource = source;
      },
      applyGeneratedTrajectory(uuid: string, trajectory: TrajectoryFile) {
        const path = self.pathlist.paths.get(uuid);
        if (!path) throw new Error("Trajectory no longer exists");
        path.applyGeneratedFile(trajectory);
      },
      replaceContents(contents: DocumentContents): { error: unknown } | null {
        const uuids = new Set<string>();
        const fileNames = new Set<string>();
        for (const entry of contents.trajectories) {
          if (uuids.has(entry.document.uuid)) {
            return {
              error: new Error(
                `Duplicate trajectory UUID: ${entry.document.uuid}`
              )
            };
          }
          const name = entry.fileName.toLowerCase();
          if (fileNames.has(name)) {
            return {
              error: new Error(
                `Duplicate trajectory filename: ${entry.fileName}`
              )
            };
          }
          uuids.add(entry.document.uuid);
          fileNames.add(name);
        }
        const previous = getSnapshot(self);
        try {
          self.pathlist.deleteAll();
          self.name = contents.project.name;
          self.uuid = contents.project.uuid;
          self.fieldId = contents.project.fieldId;
          self.variablesFile = contents.project.variablesFile;
          self.configCache = contents.project.config;
          self.codegen.deserializeFile(contents.project.codegen);
          self.variablesSource = contents.variablesSource;
          contents.trajectories.forEach((entry, index) =>
            self.pathlist.addFile(
              entry.fileName,
              entry.document,
              index === contents.trajectories.length - 1
            )
          );
        } catch (error) {
          try {
            applySnapshot(self, previous);
          } catch (restoreError) {
            return {
              error: new AggregateError(
                [error, restoreError],
                "Could not load the project or restore the previous document"
              )
            };
          }
          return { error };
        }
        self.sessionRevision++;
        return null;
      },
      deserializeProjectMetadata(project: ProjectFile) {
        self.uuid = project.uuid;
        self.name = project.name;
        self.fieldId = project.fieldId;
        self.variablesFile = project.variablesFile;
        self.configCache = project.config;
        self.codegen.deserializeFile(project.codegen);
      },
      setType(type: SampleType) {
        self.type = type;
      },
      setSelectedSidebarItem(item: SelectableItemTypes) {
        self.history.withoutUndo(() => {
          self.selectedSidebarItem = item;
        });
      },
      setHoveredSidebarItem(item: SelectableItemTypes | undefined) {
        self.history.withoutUndo(() => {
          self.hoveredSidebarItem = item;
        });
      },
      recordPatch(path: string) {
        if (path === "/variablesSource") self.variablesRevision++;
        if (
          path === "/variablesSource" ||
          path === "/uuid" ||
          path === "/name" ||
          path === "/fieldId" ||
          path === "/variablesFile" ||
          path === "/configCache" ||
          path.startsWith("/codegen/") ||
          (path.startsWith("/pathlist/paths/") && !path.includes("/ui/"))
        ) {
          self.revision++;
        }
      },
      undo() {
        if (self.history.canUndo) {
          self.history.undo();
        }
      },
      redo() {
        if (self.history.canRedo) {
          self.history.redo();
        }
      },
      async cancelGenerationBatch() {
        const current = batch;
        if (!current) throw new Error("No generation batch is running");
        current.cancelled = true;
        for (const uuid of current.checking) {
          getEnv<Env>(self).cancelTrajectoryFreshness(uuid);
        }
        const results = await Promise.allSettled(
          [...current.active].map((uuid) =>
            getEnv<Env>(self).cancelTrajectoryGeneration(uuid)
          )
        );
        const errors = results.flatMap((result) =>
          result.status === "rejected" ? [result.reason] : []
        );
        if (errors.length) {
          throw new AggregateError(errors, "Could not cancel generation batch");
        }
        await current.finished;
      },
      async generateMultiple(uuidsToGenerate: string[], outdatedOnly = false) {
        if (batch) throw new Error("Batch generation is already running");
        let finish = () => {};
        const finished = new Promise<void>((resolve) => {
          finish = resolve;
        });
        const current = {
          cancelled: false,
          active: new Set<string>(),
          checking: new Set<string>(),
          finished,
          finish
        };
        batch = current;
        getEnv<Env>(self).setBatchGenerating(true);
        const session = self.sessionRevision;
        const variables = self.variablesRevision;
        const errors: unknown[] = [];
        const makeWorker = async () => {
          while (!current.cancelled && uuidsToGenerate.length > 0) {
            if (
              self.sessionRevision !== session ||
              self.variablesRevision !== variables
            ) {
              current.cancelled = true;
              errors.push(
                new Error("Expression context changed during batch generation")
              );
              return;
            }
            const uuid = uuidsToGenerate.shift();
            if (uuid === undefined) return;
            const path = self.pathlist.paths.get(uuid);
            if (!path) {
              errors.push(
                new Error("A trajectory was deleted during batch generation")
              );
              continue;
            }
            if (path.ui.generating || path.params.waypoints.length < 2)
              continue;
            try {
              if (outdatedOnly) {
                current.checking.add(uuid);
                try {
                  await getEnv<Env>(self).checkTrajectoryFreshness(uuid);
                } finally {
                  current.checking.delete(uuid);
                }
              }
              if (current.cancelled) return;
              if (
                self.sessionRevision !== session ||
                self.variablesRevision !== variables ||
                self.pathlist.paths.get(uuid) !== path
              ) {
                throw new Error("Trajectory changed while checking freshness");
              }
              if (path.ui.generating || (outdatedOnly && path.ui.upToDate))
                continue;
              current.active.add(uuid);
              try {
                await this.generatePath(uuid);
              } finally {
                current.active.delete(uuid);
              }
            } catch (e) {
              if (!current.cancelled) errors.push(e);
            }
          }
        };
        try {
          const numWorkers = await Commands.getWorkerCount();
          if (!Number.isSafeInteger(numWorkers) || numWorkers < 1) {
            throw new Error("Invalid generator worker count");
          }
          await Promise.all(
            Array.from(
              { length: Math.min(numWorkers, uuidsToGenerate.length) },
              makeWorker
            )
          );
          if (errors.length > 0) {
            throw new AggregateError(
              errors,
              "Could not generate all trajectories"
            );
          }
        } finally {
          if (batch === current) {
            batch = undefined;
            getEnv<Env>(self).setBatchGenerating(false);
          }
          current.finish();
        }
        if (!current.cancelled) await genJavaFiles();
      },
      async generateAll() {
        // make sure the currently active path is generated first
        const uuidsToGenerate: string[] = [self.pathlist.activePathUUID];

        self.pathlist.paths.forEach((pathStore) => {
          if (pathStore.uuid !== self.pathlist.activePathUUID) {
            uuidsToGenerate.push(pathStore.uuid);
          }
        });
        await this.generateMultiple(uuidsToGenerate);
      },
      async generateAllOutdated() {
        await this.generateMultiple([...self.pathlist.paths.keys()], true);
      },

      async generatePath(uuid: string) {
        const pathStore = self.pathlist.paths.get(uuid);
        if (pathStore === undefined) {
          throw new Error("Trajectory no longer exists");
        }
        const points = pathStore.params.waypoints;
        if (points.length < 2) {
          return;
        }

        pathStore.params.constraints
          .filter((constraint) => constraint.enabled)
          .forEach((constraint) => {
            if (constraint.issues(points).length > 0) {
              throw new Error(constraint.issues(points).join(", "));
            }
          });

        await getEnv<Env>(self).generateTrajectory(uuid);
      }
    };
  })
  .views((self) => ({
    replace(contents: DocumentContents) {
      const result = self.history.withoutUndo(() =>
        self.replaceContents(contents)
      );
      if (result !== null) throw result.error;
      self.history.clear();
    }
  }))
  .actions((self) => ({
    afterCreate() {
      self.history = UndoManager.create({}, { targetStore: self });
      onPatch(self, (patch) => self.recordPatch(patch.path));
    }
  }))
  .actions((self) => {
    return {
      generatePathWithToasts(activePathUUID: string) {
        tracing.debug("generatePathWithToasts", activePathUUID);
        const path = self.pathlist.paths.get(activePathUUID)!;
        if (path.ui.generating) {
          return Promise.resolve();
        }
        toast.dismiss();

        const pathName = path.name;
        if (pathName === undefined) {
          toast.error("Tried to generate unknown path.");
        }
        return toast.promise(self.generatePath(activePathUUID), {
          error: {
            render({ data, toastProps }) {
              tracing.error("generatePathWithToasts:", data);
              return `Can't generate "${pathName}": ` + (data as string);
            }
          }
        });
      },
      zoomToFitWaypoints() {
        const waypoints = self.pathlist.activePath.params.waypoints;
        if (waypoints.length <= 0) {
          return;
        }

        let xMin = Infinity;
        let xMax = -Infinity;
        let yMin = Infinity;
        let yMax = -Infinity;

        for (const waypoint of waypoints) {
          const position = waypoint.pose.val?.translation;
          if (!position) continue;
          xMin = Math.min(xMin, position.x);
          xMax = Math.max(xMax, position.x);
          yMin = Math.min(yMin, position.y);
          yMax = Math.max(yMax, position.y);
        }
        if (!Number.isFinite(xMin)) return;

        const x = (xMin + xMax) / 2;
        const y = (yMin + yMax) / 2;
        let k = 10 / (xMax - xMin) + 0.01;

        // x-scaling desmos graph: https://www.desmos.com/calculator/5ie360vse3

        if (k > 1.7) {
          k = 1.7;
        }

        this.callCenter(x, y, k);
      },
      zoomIn() {
        window.dispatchEvent(new CustomEvent("zoomIn"));
      },
      zoomOut() {
        window.dispatchEvent(new CustomEvent("zoomOut"));
      },

      // x, y, k are the center coordinates (x, y) and scale factor (k)
      callCenter(x: number, y: number, k: number) {
        window.dispatchEvent(
          new CustomEvent("center", { detail: { x, y, k } })
        );
      }
    };
  });
export type IDocumentStore = Instance<typeof DocumentStore>;
export default DocumentStore;
