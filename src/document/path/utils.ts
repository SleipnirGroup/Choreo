import { IWaypointScope } from "../ConstraintStore";
import { IHolonomicWaypointStore } from "../HolonomicWaypointStore";

export function findUUIDIndex(uuid: string, items: { uuid: string }[]) {
  return items.findIndex((wpt) => wpt.uuid === uuid);
}

export function getByWaypointID(
  id: IWaypointScope | undefined,
  points: IHolonomicWaypointStore[]
): IHolonomicWaypointStore | undefined {
  if (id === undefined) {
    return undefined;
  } else if (id === "first") {
    return points[0];
  } else if (id === "last") {
    return points[points.length - 1];
  } else if (typeof id.uuid === "string") {
    return points[findUUIDIndex(id.uuid, points)];
  }
}
