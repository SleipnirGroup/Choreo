import { Instance, getEnv, getParent, isAlive, types } from "mobx-state-tree";
import type { WaypointID } from "@choreo/document";
import { EventMarker, EventMarkerData } from "./schema/DocumentTypes";
import { WaypointScope } from "./ConstraintStore";
import { Env } from "./DocumentManager";
import { ScalarExpressionStore } from "./ScalarExpressionStore";
import { IChoreoTrajectoryStore } from "./path/ChoreoTrajectoryStore";
import { IHolonomicPathStore } from "./path/HolonomicPathStore";
import { findUUIDIndex, getByWaypointID } from "./path/utils";

// When adding new fields, consult
// https://choreo.autos/contributing/schema-upgrade/
// to see all the places that change with every schema upgrade.
export const EventMarkerDataStore = types
  .model("EventMarkerData", {
    target: WaypointScope,
    targetTime: types.maybeNull(types.number),
    offset: ScalarExpressionStore
  })
  .volatile((self) => ({
    /** Just used to preserve the index of the target during generation */
    trajectoryTargetIndex: undefined as number | undefined
  }))
  .views((self) => ({
    getPath(): IHolonomicPathStore {
      const path: IHolonomicPathStore = getParent<IHolonomicPathStore>(
        getParent<IChoreoTrajectoryStore>(getParent<IEventMarkerStore[]>(self))
      );
      return path;
    },
    get timestamp(): number | undefined {
      if (self.targetTime === null || self.offset.val === null) {
        return undefined;
      }
      return self.targetTime + self.offset.val;
    },
    getTargetIndex(): number | undefined {
      const path: IHolonomicPathStore = this.getPath();
      if (path === undefined) {
        return undefined;
      }
      const startScope = self.target;
      if (startScope === undefined) {
        return undefined;
      }
      const waypoint = getByWaypointID(startScope, path.params.waypoints);
      if (waypoint === undefined) return undefined;
      return findUUIDIndex(waypoint.uuid, path.params.waypoints);
    },
    getTargetTimestamp(target: WaypointID): number | null {
      const path = this.getPath();
      const waypoint = getByWaypointID(target, path.params.waypoints);
      const index = path.snapshot?.waypoints.findIndex(
        (point) => point.uuid === waypoint?.uuid
      ) ?? -1;
      return index < 0 ? null : (path.trajectory.waypoints[index] ?? null);
    }
  }))
  .views((self) => ({
    get serialize(): EventMarkerData {
      return {
        target: self.target,
        offset: self.offset.serialize,
        targetTime: self.targetTime
      };
    }
  }))
  .actions((self) => ({
    deserialize(ser: EventMarkerData) {
      self.target = ser.target;
      self.targetTime = ser.targetTime;
      self.offset.deserialize(ser.offset);
    },
    setTarget(target: WaypointID) {
      self.target = target;
      self.targetTime = self.getTargetTimestamp(target);
    },
    refreshTargetTimestamp() {
      const path = self.getPath();
      const waypoint = getByWaypointID(self.target, path.params.waypoints);
      if (typeof self.target === "object" && !waypoint) return;
      self.targetTime = self.getTargetTimestamp(self.target);
    },
    setTargetTimestamp(timestamp: number | undefined) {
      self.targetTime = timestamp ?? null;
    },
    setTrajectoryTargetIndex(index: number | undefined) {
      self.trajectoryTargetIndex = index;
    },
    cacheOffset(source: string, value: number) {
      if (!Number.isFinite(value)) throw new Error("Invalid marker offset");
      if (self.offset.exp !== source || self.offset.val === value) return;
      getEnv<Env>(self).history().withoutUndo(() => self.offset.setValue(value));
    }
  }))
  .views((self) => ({
    /**
     *
     * @returns Returns undefined if the marker does not have both a timestamp and a target timestamp.
     * Otherwise, returns whether the target waypoint and the marker timestamp are on the same split part.
     */
    isInSameSegment(traj: IChoreoTrajectoryStore): boolean | undefined {
      let retVal: boolean | undefined = true;
      const targetTimestamp = self.targetTime;
      const timestamp = self.timestamp;
      if (targetTimestamp === null || timestamp === undefined) {
        retVal = undefined;
        return undefined;
      } else if (self.offset.val === 0) {
        return true;
      } else {
        const splitTimes = traj.splits.map((idx) => traj.samples[idx]?.time);
        [0, ...splitTimes, traj.getTotalTimeSeconds()].forEach(
          (stopTimestamp) => {
            if (
              (targetTimestamp < stopTimestamp && timestamp > stopTimestamp) ||
              (targetTimestamp > stopTimestamp && timestamp < stopTimestamp)
            ) {
              retVal = false;
            }
          }
        );
      }
      return retVal;
    }
  }));
// When adding new fields, consult
// https://choreo.autos/contributing/schema-upgrade/
// to see all the places that change with every schema upgrade.
export const EventMarkerStore = types
  .model("GeneralMarker", {
    name: types.string,
    from: EventMarkerDataStore,
    uuid: types.identifier,
    enabled: true
  })
  .views((self) => ({
    get serialize(): EventMarker {
      return {
        uuid: self.uuid,
        name: self.name,
        from: self.from.serialize,
        enabled: self.enabled
      };
    },
    get selected(): boolean {
      if (!isAlive(self)) {
        return false;
      }
      return self.uuid === getEnv<Env>(self).selectedSidebar();
    }
  }))
  .actions((self) => ({
    setName(name: string) {
      self.name = name;
    },
    setEnabled(enabled: boolean) {
      self.enabled = enabled;
    },
    deserialize(ser: EventMarker) {
      if (self.uuid !== ser.uuid) {
        throw new Error("Cannot change an event marker UUID");
      }
      self.name = ser.name;
      self.enabled = ser.enabled;
      self.from.deserialize(ser.from);
    },
    setSelected(selected: boolean) {
      if (selected && !self.selected) {
        getEnv<Env>(self).select(
          getParent<IEventMarkerStore[]>(self)?.find(
            (point) => self.uuid == point.uuid
          )
        );
      }
    }
  }));
export type IEventMarkerStore = Instance<typeof EventMarkerStore>;
