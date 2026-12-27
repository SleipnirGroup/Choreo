import { Instance, getEnv, types } from "mobx-state-tree";
import type { Trajectory, Waypoint } from "./schema/DocumentTypes";
import type { TrajectoryFile, WaypointID } from "@choreo/document";
import { Env } from "./DocumentManager";
import {
  HolonomicPathStore,
  IHolonomicPathStore
} from "./path/HolonomicPathStore";
import { SavingState } from "./UIStateStore";
import {
  addErrorMessages,
  isValidIdentifier,
  NameIssue
} from "./path/NameIsIdentifier";

export const PathListStore = types
  .model("PathListStore", {
    paths: types.map(HolonomicPathStore),
    activePathUUID: "",
    defaultPath: types.maybe(HolonomicPathStore)
  })
  .views((self) => {
    return {
      toJSON(): any {
        const obj: any = {};
        self.paths.forEach((path) => {
          obj[path.name] = path;
        });
        return obj;
      },
      get pathNames() {
        return Array.from(self.paths.values()).map(
          (pathStore) => pathStore.name
        );
      },
      pathNamesBesides(uuid?: string) {
        let paths = Array.from(self.paths.values());
        if (uuid !== undefined) {
          paths = paths.filter((path) => path.uuid !== uuid);
        }
        return paths.map((path) => path.name);
      },

      get pathUUIDs() {
        return Array.from(self.paths.keys());
      }
    };
  })
  .views((self) => ({
    validateName(name: string, thisUUID?: string): NameIssue | undefined {
      if (
        Array.from(self.paths.values()).some(
          (path) =>
            path.uuid !== thisUUID &&
            (path.name === name ||
              path.fileName.toLowerCase() === `${name}.traj`.toLowerCase())
        )
      ) {
        return addErrorMessages({ kind: "Exists", name });
      }
      return isValidIdentifier(name);
    }
  }))
  .actions((self) => {
    return {
      disambiguateName(name: string) {
        let usedName = name;
        let disambig = 1;
        while (self.validateName(usedName)?.kind === "Exists") {
          usedName = `${name}_copy${disambig.toFixed(0)}`;
          disambig++;
        }
        return usedName;
      },
      setActivePathUUID(uuid: string) {
        if (self.pathUUIDs.includes(uuid) || uuid === self.defaultPath!.uuid) {
          self.activePathUUID = uuid;
        }
      },
      addDefaultPath() {
        const usedName = "NoPath";
        const newUUID = crypto.randomUUID();
        const path = HolonomicPathStore.create({
          uuid: newUUID,
          name: usedName,
          params: {
            constraints: [],
            waypoints: [],
            targetDt: { exp: "0.05 s", val: 0.05 }
          },
          ui: {
            visibleWaypointsEnd: 0,
            visibleWaypointsStart: 0,
            savingState: SavingState.SAVED
          },
          snapshot: null,
          trajectory: {
            waypoints: [],
            samples: [],
            splits: []
          },
          markers: []
        });
        path.disableExport();
        self.defaultPath = path;
        self.activePathUUID = path.uuid;
      },
      addPath(
        name: string,
        select: boolean = false,
        contents?: Trajectory,
        uuid?: string
      ): string {
        const usedName = this.disambiguateName(name);
        const env = getEnv<Env>(self);
        const newUUID = uuid ?? crypto.randomUUID();
        if (self.paths.has(newUUID)) {
          throw new Error(`Duplicate trajectory UUID: ${newUUID}`);
        }
        env.startGroup(() => {
          try {
            const path = HolonomicPathStore.create({
              uuid: newUUID,
              name: usedName,
              params: {
                constraints: [],
                waypoints: [],
                targetDt: { exp: "0.05 s", val: 0.05 }
              },
              ui: {
                visibleWaypointsEnd: 0,
                visibleWaypointsStart: 0,
                savingState: SavingState.SAVED
              },
              snapshot: null,
              trajectory: {
                waypoints: [],
                samples: [],
                splits: []
              },
              markers: []
            });
            self.paths.put(path); //It's not ready yet but it needs to get the env injected
            if (contents !== undefined) {
              path.deserialize(contents);
            } else {
              path.setName(usedName);
              path.params.addConstraint("StopPoint", true, "first");
              path.params.addConstraint("StopPoint", true, "last");
            }

            if (self.paths.size === 1 || select) {
              self.activePathUUID = path.uuid;
            }
          } finally {
            env.stopGroup();
          }
        });
        return newUUID;
      },
      addFile(fileName: string, file: TrajectoryFile, select = false) {
        if (
          Array.from(self.paths.values()).some(
            (path) => path.fileName.toLowerCase() === fileName.toLowerCase()
          )
        ) {
          throw new Error(`Duplicate trajectory filename: ${fileName}`);
        }
        const uuid = this.addPath(file.name, select, undefined, file.uuid);
        const path = self.paths.get(uuid);
        if (!path) throw new Error("Could not create trajectory");
        path.deserializeFile(file, fileName);
      }
    };
    // The annoying thing we have to do to add the above actions to the object before we use them below
  })
  .views((self) => ({
    get activePath(): IHolonomicPathStore {
      let path = self.paths.get(self.activePathUUID);
      if (path === undefined) {
        self.addPath("NewPath", true);
        path = self.paths.get(self.activePathUUID);
      }
      return path as IHolonomicPathStore;
    }
  }))
  .actions((self) => {
    return {
      deleteAll() {
        self.activePathUUID = self.defaultPath!.uuid;
        self.paths.clear();
      },
      deletePath(uuid: string) {
        if (self.paths.size === 1) {
          self.setActivePathUUID(self.defaultPath!.uuid);
        } else if (self.activePathUUID === uuid) {
          self.setActivePathUUID(self.pathUUIDs[0]);
        }
        self.paths.delete(uuid);
      },
      duplicatePath(uuid: string) {
        if (self.pathUUIDs.includes(uuid)) {
          const oldPath = self.paths.get(uuid);
          // shouldn't hit this ever since we checked if the path exists
          if (oldPath === undefined) {
            return;
          }
          const newuuid = self.addPath(oldPath.name, true);
          const path = self.paths.get(newuuid);
          const copyOfOldPath = structuredClone(oldPath.file);
          copyOfOldPath.uuid = newuuid;
          copyOfOldPath.name = path!.name;
          const waypointIds = new Map<string, string>();
          const constraintIds = new Map<string, string>();
          const remap = (ids: Map<string, string>, id: string) => {
            let next = ids.get(id);
            if (next === undefined) {
              next = crypto.randomUUID();
              ids.set(id, next);
            }
            return next;
          };
          const remapWaypoints = (waypoints: Waypoint[]) => {
            waypoints.forEach((point) => {
              point.uuid = remap(waypointIds, point.uuid);
            });
          };
          remapWaypoints(copyOfOldPath.params.waypoints);
          if (copyOfOldPath.snapshot) {
            remapWaypoints(copyOfOldPath.snapshot.waypoints);
          }
          const remapReference = (id: WaypointID): WaypointID =>
            typeof id === "string"
              ? id
              : { uuid: waypointIds.get(id.uuid) ?? id.uuid };
          const parametersToRemap = copyOfOldPath.snapshot
            ? [copyOfOldPath.params, copyOfOldPath.snapshot]
            : [copyOfOldPath.params];
          for (const parameters of parametersToRemap) {
            for (const constraint of parameters.constraints) {
              constraint.uuid = remap(constraintIds, constraint.uuid);
              constraint.from = remapReference(constraint.from);
              if (constraint.to !== undefined)
                constraint.to = remapReference(constraint.to);
            }
          }
          for (const marker of copyOfOldPath.events) {
            marker.uuid = crypto.randomUUID();
            if (marker.from.target !== undefined) {
              marker.from.target = remapReference(marker.from.target);
            }
          }
          path!.deserializeFile(copyOfOldPath, `${copyOfOldPath.name}.traj`);
          getEnv<Env>(self).select(undefined);
        }
      }
    };
  })
  .views((self) => ({
    get activePath(): IHolonomicPathStore {
      let path = self.paths.get(self.activePathUUID);
      if (path === undefined) {
        path = self.defaultPath;
      }
      return path as IHolonomicPathStore;
    }
  }));

export type IPathListStore = Instance<typeof PathListStore>;
