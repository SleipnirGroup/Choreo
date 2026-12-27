import { IReactionDisposer, reaction } from "mobx";
import type {
  Parameters,
  RobotConfig as EvaluatedRobotConfig,
  TrajectoryFile,
  WaypointID
} from "@choreo/document";
import {
  IAnyStateTreeNode,
  Instance,
  destroy,
  getEnv,
  getParentOfType,
  types
} from "mobx-state-tree";
import {
  EventMarker,
  Expr,
  TRAJ_SCHEMA_VERSION,
  Waypoint,
  type Trajectory
} from "../schema/DocumentTypes";
import { Env, uiState } from "../DocumentManager";
import { EventMarkerStore, IEventMarkerStore } from "../EventMarkerStore";
import {
  DEFAULT_WAYPOINT,
  IHolonomicWaypointStore
} from "../HolonomicWaypointStore";
import { ChoreoPathStore } from "./ChoreoPathStore";
import { ChoreoTrajectoryStore } from "./ChoreoTrajectoryStore";
import { PathUIStore } from "./PathUIStore";
import { findUUIDIndex } from "./utils";
import { toast } from "react-toastify";
export function waypointIDToText(
  id: WaypointID | undefined,
  points: IHolonomicWaypointStore[]
) {
  if (id == undefined) return "?";
  if (id == "first") return "Start";
  if (id == "last") return "End";
  return findUUIDIndex(id.uuid, points) + 1;
}

function newEventMarker(): EventMarker {
  return {
    uuid: crypto.randomUUID(),
    name: "Marker",
    enabled: true,
    from: {
      target: "first",
      offset: { exp: "0 s", val: 0 },
      targetTime: null
    }
  };
}
// When adding new fields, consult
// https://choreo.autos/contributing/schema-upgrade/
// to see all the places that change with every schema upgrade.
export const HolonomicPathStore = types
  .model("HolonomicPathStore", {
    snapshot: types.maybeNull(types.frozen<Parameters>()),
    params: ChoreoPathStore,
    trajectory: ChoreoTrajectoryStore,
    ui: PathUIStore,
    markers: types.array(EventMarkerStore),
    name: "",
    fileName: "",
    generatedConfig: types.maybeNull(types.frozen<EvaluatedRobotConfig>()),
    uuid: types.identifier
  })
  .views((self) => {
    return {
      get handle(): number {
        return self.uuid
          .split("")
          .reduce((a, b) => ((a << 5) - a + b.charCodeAt(0)) | 0, 0);
      },
      canGenerate(): boolean {
        return self.params.waypoints.length >= 2 && !self.ui.generating;
      },
      canExport(): boolean {
        return self.trajectory.samples.length >= 2;
      },
      get serialize(): Trajectory {
        const markers = self.markers.map((m) => m.serialize);
        return {
          name: self.name,
          version: TRAJ_SCHEMA_VERSION,
          params: self.params.serialize,
          trajectory: self.trajectory.serialize,
          snapshot: self.snapshot,
          events: markers
        };
      },
      get file(): TrajectoryFile {
        return {
          uuid: self.uuid,
          name: self.name,
          version: 4,
          config: self.generatedConfig,
          snapshot: self.snapshot,
          params: self.params.serialize,
          output: self.trajectory.fileOutput,
          events: self.markers.map((marker) => marker.serialize)
        };
      },
      lowestSelectedPoint(): IHolonomicWaypointStore | null {
        for (const point of self.params.waypoints) {
          if (point.selected) return point;
        }
        return null;
      }
    };
  })
  .views((self) => {
    return {
      waypointTimestamps(): number[] {
        return self.trajectory.waypoints;
      }
    };
  })
  .actions((self) => {
    return {
      deleteMarkerUUID(uuid: string) {
        const index = self.markers.findIndex((m) => m.uuid === uuid);
        if (index >= 0 && index < self.markers.length) {
          destroy(self.markers[index]);
          if (self.markers.length === 0) {
            return;
          } else if (self.markers[index - 1]) {
            getEnv<Env>(self).select(self.markers[index - 1]);
          } else if (self.markers[index + 1]) {
            getEnv<Env>(self).select(self.markers[index + 1]);
          }
        }
      },
      addEventMarker(marker?: EventMarker): IEventMarkerStore {
        const m = marker ?? newEventMarker();
        const toAdd = getEnv<Env>(self).create.EventMarkerStore(m);

        self.markers.push(toAdd);
        toAdd.deserialize(m);
        return toAdd;
      },
      refreshMarkerAnchors() {
        self.markers.forEach((marker) => marker.from.refreshTargetTimestamp());
      },
      setSnapshot(snap: Parameters | null) {
        self.snapshot = snap;
      },
      applyGeneratedFile(file: TrajectoryFile) {
        if (file.uuid !== self.uuid) {
          throw new Error("Cannot apply output to a different trajectory");
        }
        if (file.events.length !== self.markers.length) {
          throw new Error("A marker changed while applying generated output");
        }
        const markerTimes = self.markers.map((marker) => {
          const generated = file.events.find(
            (event) => event.uuid === marker.uuid
          );
          if (!generated) {
            throw new Error("A marker changed while applying generated output");
          }
          return generated.from.targetTime;
        });
        self.generatedConfig = file.config;
        self.snapshot = file.snapshot;
        self.trajectory.deserializeFileOutput(file.output);
        self.markers.forEach((marker, index) =>
          marker.from.setTargetTimestamp(markerTimes[index] ?? undefined)
        );
        self.ui.setUpToDate(true);
      },
      setName(name: string) {
        self.name = name;
        self.fileName = `${name}.traj`;
      },
      addWaypoint(waypoint?: Partial<Waypoint>): IHolonomicWaypointStore {
        self.params.waypoints.push(
          getEnv<Env>(self).create.WaypointStore(
            Object.assign(
              { ...DEFAULT_WAYPOINT, uuid: crypto.randomUUID() },
              waypoint
            )
          )
        );
        self.markers.forEach((marker) => marker.from.refreshTargetTimestamp());
        if (self.params.waypoints.length === 1) {
          getEnv<Env>(self).select(self.params.waypoints[0]);
        }

        // Initialize waypoints
        if (typeof self.ui.visibleWaypointsStart === "undefined") {
          self.ui.setVisibleWaypointsStart(0);
          self.ui.setVisibleWaypointsEnd(0);
        }

        // Make the new waypoint visible by default if the (now) penultimate waypoint is already visible
        if (self.ui.visibleWaypointsEnd === self.params.waypoints.length - 2) {
          self.ui.setVisibleWaypointsEnd(self.params.waypoints.length - 1);
        }

        return self.params.waypoints[self.params.waypoints.length - 1];
      },
      checkUpToDate(): Promise<void> {
        return getEnv<Env>(self).checkTrajectoryFreshness(self.uuid);
      }
    };
  })
  .actions((self) => {
    return {
      processGenerationResult(ser: Trajectory) {
        self.trajectory.deserialize(ser.trajectory);
        self.markers.forEach((m) => {
          const index = m.from.trajectoryTargetIndex;
          if (index === undefined) {
            m.from.setTargetTimestamp(undefined);
          } else {
            m.from.setTargetTimestamp(ser.trajectory.waypoints[index]);
          }
        });
        self.setSnapshot(ser.snapshot);
        self.ui.setUpToDate(true);
      },

      deserialize(ser: Trajectory) {
        self.name = ser.name;
        self.snapshot = ser.snapshot;
        self.params.deserialize(ser.params);
        self.trajectory.deserialize(ser.trajectory);
        self.markers.clear();
        ser.events.forEach((m) => {
          self.addEventMarker(m);
        });
        self.checkUpToDate();
      },
      deserializeFile(file: TrajectoryFile, fileName: string) {
        if (file.uuid !== self.uuid) {
          throw new Error("Cannot change a trajectory UUID");
        }
        self.name = file.name;
        self.fileName = fileName;
        self.generatedConfig = file.config;
        self.snapshot = file.snapshot;
        self.params.deserialize(file.params);
        self.trajectory.deserializeFileOutput(file.output);
        self.markers.clear();
        file.events.forEach((marker) => self.addEventMarker(marker));
        self.ui.setVisibleWaypointsStart(0);
        self.ui.setVisibleWaypointsEnd(
          Math.max(0, file.params.waypoints.length - 1)
        );
      }
    };
  })
  .actions((self) => {
    let autosaveDisposer: IReactionDisposer;
    let robotConfigListenerDisposer: IReactionDisposer;
    let checkUpToDateDebounceId: ReturnType<typeof setTimeout> | undefined;
    let exportEnabled = true;
    const performSave = () => {
      if (exportEnabled && uiState.hasSaveLocation) {
        void getEnv<Env>(self)
          .exporter(self.uuid)
          .catch((error: unknown) =>
            toast.error(`Could not save trajectory: ${String(error)}`)
          );
      }
    };
    const afterCreate = () => {
      // Anything accessed in self.serialize will cause the trajectory to be marked stale
      // this is a reaction, not an autorun so that the effect does not happen
      // when mobx first runs it to determine dependencies.
      autosaveDisposer = reaction(
        () => {
          return self.serialize;
        },
        () => {
          self.checkUpToDate();
        }
      );
      robotConfigListenerDisposer = reaction(
        () => [self.generatedConfig, self.snapshot, self.trajectory.fileOutput],
        () => {
          clearTimeout(checkUpToDateDebounceId);
          checkUpToDateDebounceId = setTimeout(() => self.checkUpToDate(), 50);
        }
      );
    };
    /**Only to be used on the default path*/
    const disableExport = () => {
      exportEnabled = false;
    };
    const beforeDestroy = () => {
      clearTimeout(checkUpToDateDebounceId);
      autosaveDisposer();
      robotConfigListenerDisposer();
    };
    return {
      afterCreate,
      disableExport,
      beforeDestroy,
      retrySave: performSave
    };
  });
// TS complains of circular dependencies if we directly alias this
// eslint-disable-next-line @typescript-eslint/no-empty-object-type
export interface IHolonomicPathStore extends Instance<
  typeof HolonomicPathStore
> {}
export function getPathStore(self: IAnyStateTreeNode): IHolonomicPathStore {
  const path: IHolonomicPathStore = getParentOfType(self, HolonomicPathStore);
  return path;
}
