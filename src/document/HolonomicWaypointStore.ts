import { Instance, getEnv, getParent, isAlive, types } from "mobx-state-tree";
import type { Pose2d, Waypoint } from "@choreo/document";
import { Env } from "./DocumentManager";
import { literalPose, PoseExpressionStore } from "./PoseExpressionStore";
import { NavbarItemData } from "./UIData";
import { tracing } from "./tauriTracing";

export const DEFAULT_WAYPOINT: Omit<Waypoint, "uuid"> = {
  pose: literalPose(0, 0, 0),
  fixTranslation: true,
  fixHeading: true,
  intervals: 10,
  split: false,
  overrideIntervals: false
};
// When adding new fields, consult
// https://choreo.autos/contributing/schema-upgrade/
// to see all the places that change with every schema upgrade.
export const HolonomicWaypointStore = types
  .model("WaypointStore", {
    pose: PoseExpressionStore,
    fixTranslation: true,
    fixHeading: true,
    intervals: 10,
    overrideIntervals: false,
    split: false,
    uuid: types.identifier
  })
  .views((self) => {
    return {
      get type(): number {
        return self.fixTranslation
          ? self.fixHeading ? 0 : 1
          : self.fixHeading ? 3 : 2;
      },
      get selected(): boolean {
        if (!isAlive(self)) {
          return false;
        }
        return self.uuid === getEnv<Env>(self).selectedSidebar();
      },
      get serialize(): Waypoint {
        return {
          uuid: self.uuid,
          pose: self.pose.serialize,
          fixTranslation: self.fixTranslation,
          fixHeading: self.fixHeading,
          intervals: self.intervals,
          overrideIntervals: self.overrideIntervals,
          split: self.split
        };
      }
    };
  })
  .views((self) => ({
    get typeName() {
      return NavbarItemData[self.type].name;
    },
    isLast(): boolean {
      try {
        const list = getParent<IHolonomicWaypointStore[]>(self);
        return list[list.length - 1]?.uuid === self.uuid;
      } catch (e) {
        tracing.error(e);
        return false;
      }
    }
  }))
  .actions((self) => {
    return {
      deserialize(point: Waypoint) {
        self.pose.deserialize(point.pose);
        self.fixTranslation = point.fixTranslation;
        self.fixHeading = point.fixHeading;
        self.intervals = point.intervals;
        self.overrideIntervals = point.overrideIntervals;
        self.split = point.split;
      },
      setFixTranslation(fixTranslation: boolean) {
        self.fixTranslation = fixTranslation;
      },
      setFixHeading(fixHeading: boolean) {
        self.fixHeading = fixHeading;
      },
      setSelected(selected: boolean) {
        if (selected && !self.selected) {
          getEnv<Env>(self).select(
            getParent<IHolonomicWaypointStore[]>(self)?.find(
              (point) => self.uuid == point.uuid
            )
          );
        }
      },
      setIntervals(count: number) {
        self.intervals = count;
      },
      setOverrideIntervals(override: boolean) {
        self.overrideIntervals = override;
      },
      setSplit(split: boolean) {
        self.split = split;
      },
      cachePose(source: string, value: Pose2d) {
        if (self.pose.exp !== source) return;
        const previous = self.pose.val;
        if (
          previous?.translation.x === value.translation.x &&
          previous.translation.y === value.translation.y &&
          previous.rotation.radians === value.rotation.radians
        ) return;
        getEnv<Env>(self).history().withoutUndo(() => self.pose.setValue(value));
      }
    };
  })
  .actions((self) => ({
    setType(type: number) {
      self.setFixHeading(type == 0 || type == 3);
      self.setFixTranslation(type == 0 || type == 1);
    }
  }))
  .views((self) => ({
    copyToClipboard(evt: ClipboardEvent) {
      tracing.info("copying waypoint to", evt.clipboardData);
      const content = JSON.stringify({
        dataType: "choreo/waypoint",
        ...self.serialize
      });
      evt.clipboardData?.setData("text/plain", content);
      console.log(evt.clipboardData);
    }
  }));
export type IHolonomicWaypointStore = Instance<typeof HolonomicWaypointStore>;
