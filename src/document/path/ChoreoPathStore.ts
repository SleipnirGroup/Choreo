import { Instance, destroy, getEnv, getParent, types } from "mobx-state-tree";
import { moveItem } from "mobx-utils";
import { ChoreoPath, Constraint, Waypoint } from "../schema/DocumentTypes";
import type { ConstraintKey, ConstraintDataTypeMap } from "../UIData";
import type { Expr as SchemaExpr } from "@choreo/document";
import {
  ConstraintStore,
  IConstraintStore,
  IWaypointScope
} from "../ConstraintStore";
import { Env } from "../DocumentManager";
import type { IHolonomicPathStore } from "./HolonomicPathStore";
import { ScalarExpressionStore } from "../ScalarExpressionStore";
import {
  DEFAULT_WAYPOINT,
  HolonomicWaypointStore,
  IHolonomicWaypointStore
} from "../HolonomicWaypointStore";

// When adding new fields, consult
// https://choreo.autos/contributing/schema-upgrade/
// to see all the places that change with every schema upgrade.
export const ChoreoPathStore = types
  .model("ChoreoPathStore", {
    waypoints: types.array(HolonomicWaypointStore),
    constraints: types.array(ConstraintStore),
    targetDt: ScalarExpressionStore
  })
  .views((self) => ({
    get nonGuessPoints() {
      return self.waypoints.filter((waypoint) => !(waypoint.type == 2));
    },
    get nonGuessOrEmptyPoints() {
      return self.waypoints.filter((waypoint) => waypoint.type == 2);
    }
  }))
  .views((self) => ({
    get serialize(): ChoreoPath<SchemaExpr> {
      return {
        waypoints: self.waypoints.map((w) => w.serialize),
        constraints: self.constraints.flatMap((constraint) => {
          const con = constraint;
          const toReturn: Constraint = {
            uuid: con.uuid,
            data: con.data.serialize,
            enabled: con.enabled,
            from: con.from,
            to: con.to
          };
          return toReturn;
        }),
        targetDt: self.targetDt.serialize
      };
    }
  }))
  .actions((self) => ({
    addConstraint<K extends ConstraintKey>(
      key: K,
      enabled: boolean,
      from: IWaypointScope,
      to?: IWaypointScope,
      data: Partial<ConstraintDataTypeMap[K]> = {},
      uuid?: string
    ): Instance<typeof ConstraintStore> | undefined {
      self.constraints.push(
        getEnv<Env>(self).create.ConstraintStore(
          key,
          data,
          enabled,
          from,
          to,
          uuid
        )
      );
      const store = self.constraints[self.constraints.length - 1];
      store.data.deserPartial(data);
      return store;
    },
    selectOnly(selectedIndex: number) {
      self.waypoints.forEach((point, index) => {
        point.setSelected(selectedIndex == index);
      });
    },
    reorderWaypoint(startIndex: number, endIndex: number) {
      moveItem(self.waypoints, startIndex, endIndex);
      getParent<IHolonomicPathStore>(self).refreshMarkerAnchors();
    },
    addWaypoint(waypoint?: Partial<Waypoint>): IHolonomicWaypointStore {
      self.waypoints.push(
        getEnv<Env>(self).create.WaypointStore(
          Object.assign(
            { ...DEFAULT_WAYPOINT, uuid: crypto.randomUUID() },
            waypoint
          )
        )
      );
      if (self.waypoints.length === 1) {
        getEnv<Env>(self).select(self.waypoints[0]);
      }
      getParent<IHolonomicPathStore>(self).refreshMarkerAnchors();
      return self.waypoints[self.waypoints.length - 1];
    },
    deleteWaypoint(id: number | string) {
      let index = 0;
      if (typeof id === "string") {
        index = self.waypoints.findIndex((point) => point.uuid === id);
        if (index == -1) return;
      } else {
        index = id;
      }
      if (self.waypoints[index] === undefined) {
        return;
      }
      const uuid = self.waypoints[index]?.uuid;
      getEnv<Env>(self).select(undefined);

      // clean up constraints
      self.constraints = self.constraints.flatMap(
        (constraint: IConstraintStore) => {
          const from = constraint.from;
          const to = constraint.to;
          // delete waypoint-scope referencing deleted point directly.
          if (
            to === undefined &&
            from instanceof Object &&
            Object.hasOwn(from, "uuid") &&
            from.uuid === uuid
          ) {
            return [];
          }
          // delete zero-segment-scope referencing deleted point directly.
          if (to !== undefined) {
            const deletedIndex = index;
            const firstIsUUID =
              from instanceof Object && Object.hasOwn(from, "uuid");
            const secondIsUUID =
              to instanceof Object && Object.hasOwn(to, "uuid");
            let startIndex = constraint.getStartWaypointIndex(self.waypoints);
            let endIndex = constraint.getEndWaypointIndex(self.waypoints);
            // start/end index being undefined, given that scope is length2, means that
            // the constraint refers to an already-missing waypoint. Skip these and let the user
            // retarget them.

            if (startIndex === undefined || endIndex === undefined) {
              return constraint;
            }
            // Delete zero-length segments that refer directly and only to the waypoint
            if (
              startIndex == deletedIndex &&
              endIndex == deletedIndex &&
              (firstIsUUID || secondIsUUID)
            ) {
              return [];
            }
            // deleted start? move new start forward till first constrainable waypoint
            if (deletedIndex == startIndex && firstIsUUID) {
              startIndex++;
              // while (startIndex < endIndex) {
              //   startIndex++;
              //   // if (self.waypoints[startIndex].isConstrainable()) {
              //   //   break;
              //   // }
              // }
            } else if (deletedIndex == endIndex && secondIsUUID) {
              endIndex--;
              // deleted end? move new end backward till first constrainable waypoint
              // while (startIndex < endIndex) {
              //   endIndex--;
              //   if (self.waypoints[endIndex].isConstrainable()) {
              //     break;
              //   }
              // }
            }
            // if we shrunk to a single point and the constraint can't be wpt scope, delete constraint
            if (
              !constraint.data.def.wptScope &&
              endIndex == startIndex &&
              firstIsUUID &&
              secondIsUUID
            ) {
              return [];
            } else {
              // update
              constraint.setFrom(
                firstIsUUID ? { uuid: self.waypoints[startIndex].uuid } : from
              );
              constraint.setTo(
                secondIsUUID ? { uuid: self.waypoints[endIndex].uuid } : to
              );
              return constraint;
            }
          }
          return constraint;
        }
      ) as typeof self.constraints;

      destroy(self.waypoints[index]);
      getParent<IHolonomicPathStore>(self).refreshMarkerAnchors();
      if (self.waypoints.length === 0) {
        return;
      } else if (self.waypoints[index - 1]) {
        self.waypoints[index - 1].setSelected(true);
      } else if (self.waypoints[index + 1]) {
        self.waypoints[index + 1].setSelected(true);
      }
    },
    deleteConstraint(id: string | number) {
      let index = 0;
      if (typeof id === "string") {
        index = self.constraints.findIndex((point) => point.uuid === id);
        if (index == -1) return;
      } else {
        index = id;
      }
      getEnv<Env>(self).select(undefined);

      if (self.constraints.length === 1) {
        // no-op
      } else if (self.constraints[index - 1]) {
        self.constraints[index - 1].setSelected(true);
      } else if (self.constraints[index + 1]) {
        self.constraints[index + 1].setSelected(true);
      }
      destroy(self.constraints[index]);
    }
  }))
  .actions((self) => ({
    deserialize(ser: ChoreoPath<SchemaExpr>) {
      self.waypoints.clear();
      ser.waypoints.forEach((point: Waypoint, _index: number): void => {
        const waypoint = self.addWaypoint(point);
        waypoint.deserialize(point);
      });
      self.constraints.clear();
      ser.constraints.forEach((saved: Constraint) => {
        const { type, ...data } = saved.data;
        self.addConstraint(
          type,
          saved.enabled,
          saved.from,
          saved.to,
          data,
          saved.uuid
        );
      });
      self.targetDt.deserialize(ser.targetDt);
    }
  }));

export type IChoreoPathStore = Instance<typeof ChoreoPathStore>;
