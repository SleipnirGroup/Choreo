import { Instance, getEnv, types } from "mobx-state-tree";
import {
  Trajectory,
  type ExprOrNumber,
  type Waypoint
} from "./schema/DocumentTypes";
import type { WaypointID } from "@choreo/document";
import { Env } from "./DocumentManager";
import {
  HolonomicPathStore,
  IHolonomicPathStore
} from "./path/HolonomicPathStore";
import * as FieldDimensions from "../components/field/svg/fields/FieldDimensions";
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
      if (self.pathNamesBesides(thisUUID).includes(name)) {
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
        const env = getEnv<Env>(self);
        const path = HolonomicPathStore.create({
          uuid: newUUID,
          name: usedName,
          params: {
            constraints: [],
            waypoints: [],
            targetDt: env.vars().createExpression("0.05 s", "Time")
          },
          ui: {
            visibleWaypointsEnd: 0,
            visibleWaypointsStart: 0,
            savingState: SavingState.SAVED
          },
          snapshot: {
            waypoints: [],
            constraints: [],
            targetDt: 0.05
          },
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
        contents?: Trajectory
      ): string {
        const usedName = this.disambiguateName(name);
        const env = getEnv<Env>(self);
        const newUUID = crypto.randomUUID();
        env.startGroup(() => {
          try {
            const path = HolonomicPathStore.create({
              uuid: newUUID,
              name: usedName,
              params: {
                constraints: [],
                waypoints: [],
                targetDt: env.vars().createExpression("0.05 s", "Time")
              },
              ui: {
                visibleWaypointsEnd: 0,
                visibleWaypointsStart: 0,
                savingState: SavingState.SAVED
              },
              snapshot: {
                waypoints: [],
                constraints: [],
                targetDt: 0.05
              },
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
              path.params.addConstraint(
                "KeepInRectangle",
                false,
                "first",
                "last",
                {
                  x: {
                    exp: `${-FieldDimensions.FIELD_LENGTH / 2} m`,
                    val: -FieldDimensions.FIELD_LENGTH / 2
                  },
                  y: {
                    exp: `${-FieldDimensions.FIELD_WIDTH / 2} m`,
                    val: -FieldDimensions.FIELD_WIDTH / 2
                  },
                  w: {
                    exp: `${FieldDimensions.FIELD_LENGTH} m`,
                    val: FieldDimensions.FIELD_LENGTH
                  },
                  h: {
                    exp: `${FieldDimensions.FIELD_WIDTH} m`,
                    val: FieldDimensions.FIELD_WIDTH
                  }
                }
              );
            }

            if (self.paths.size === 1 || select) {
              self.activePathUUID = path.uuid;
            }
          } finally {
            env.stopGroup();
          }
        });
        return newUUID;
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
          const newuuid = self.addPath(oldPath.name, false);
          const path = self.paths.get(newuuid);
          const copyOfOldPath = structuredClone(oldPath.serialize);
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
          const remapWaypoints = (waypoints: Waypoint<ExprOrNumber>[]) => {
            waypoints.forEach((point) => {
              point.uuid = remap(waypointIds, point.uuid);
            });
          };
          remapWaypoints(copyOfOldPath.params.waypoints);
          remapWaypoints(copyOfOldPath.snapshot.waypoints);
          const remapReference = (id: WaypointID): WaypointID =>
            typeof id === "string"
              ? id
              : { uuid: waypointIds.get(id.uuid) ?? id.uuid };
          for (const parameters of [
            copyOfOldPath.params,
            copyOfOldPath.snapshot
          ]) {
            for (const constraint of parameters.constraints) {
              constraint.uuid = remap(constraintIds, constraint.uuid);
              constraint.from = remapReference(constraint.from);
              if (constraint.to !== undefined)
                constraint.to = remapReference(constraint.to);
            }
          }
          for (const marker of copyOfOldPath.events) {
            if (marker.from.target !== undefined) {
              marker.from.target = remapReference(marker.from.target);
            }
          }
          path!.deserialize(copyOfOldPath);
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
