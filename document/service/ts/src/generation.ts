import type {
  Constraint,
  Parameters,
  RobotConfig,
  TrajectoryFile,
  Waypoint,
  WpiPose2D,
  WpiRotation2D,
  WpiTranslation2D
} from "@choreo/document";

export type EvaluatedInput = {
  config: RobotConfig;
  trajectory: TrajectoryFile;
};

function sameValue(a: unknown, b: unknown, allowNull = false): boolean {
  if (a === null || b === null) return allowNull && a === b;
  if (Array.isArray(a)) {
    return (
      Array.isArray(b) &&
      a.length === b.length &&
      a.every((value, index) => sameValue(value, b[index], allowNull))
    );
  }
  if (typeof a === "object" && typeof b === "object" && !Array.isArray(b)) {
    const left = Object.entries(a);
    const right = Object.entries(b);
    return (
      left.length === right.length &&
      left.every(
        ([key, value]) =>
          Object.hasOwn(b, key) &&
          sameValue(value, (b as Record<string, unknown>)[key], allowNull)
      )
    );
  }
  return a === b;
}

function sameTranslation(
  a: WpiTranslation2D | null,
  b: WpiTranslation2D | null
): boolean {
  return a !== null && b !== null && a.x === b.x && a.y === b.y;
}

function sameRotation(
  a: WpiRotation2D | null,
  b: WpiRotation2D | null
): boolean {
  return a !== null && b !== null && a.radians === b.radians;
}

function samePose(a: WpiPose2D | null, b: WpiPose2D | null): boolean {
  return (
    a !== null &&
    b !== null &&
    sameTranslation(a.translation, b.translation) &&
    sameRotation(a.rotation, b.rotation)
  );
}

function waypointIndex(
  id: Constraint["from"],
  points: Waypoint[]
): number | undefined {
  if (points.length === 0) return undefined;
  if (id === "first") return 0;
  if (id === "last") return points.length - 1;
  const index = points.findIndex((point) => point.uuid === id.uuid);
  return index < 0 ? undefined : index;
}

function scope(
  constraint: Constraint,
  points: Waypoint[]
): number[] | undefined {
  const from = waypointIndex(constraint.from, points);
  if (from === undefined) return undefined;
  if (constraint.to === undefined) return [from];
  const to = waypointIndex(constraint.to, points);
  if (to === undefined) return undefined;
  return [Math.min(from, to), Math.max(from, to)];
}

function sameConstraint(
  a: Constraint,
  b: Constraint,
  points: Waypoint[]
): boolean {
  const aScope = scope(a, points);
  const bScope = scope(b, points);
  if (
    aScope === undefined ||
    bScope === undefined ||
    !sameValue(aScope, bScope)
  ) {
    return false;
  }
  const left = a.data;
  const right = b.data;
  if (left.type === "StopPoint" && right.type === "StopPoint") return true;
  if (left.type === "PointAt" && right.type === "PointAt") {
    return (
      sameTranslation(left.target.val, right.target.val) &&
      sameRotation(left.heading.val, right.heading.val) &&
      left.tolerance.val !== null &&
      left.tolerance.val === right.tolerance.val
    );
  }
  if (left.type === "Heading" && right.type === "Heading") {
    return (
      sameRotation(left.heading.val, right.heading.val) &&
      left.tolerance.val !== null &&
      left.tolerance.val === right.tolerance.val
    );
  }
  if ("max" in left && "max" in right && left.type === right.type) {
    return left.max.val !== null && left.max.val === right.max.val;
  }
  return false;
}

function sameParameters(a: Parameters, b: Parameters): boolean {
  if (a.waypoints.length !== b.waypoints.length) return false;
  let automaticIntervals = false;
  for (let index = 0; index < a.waypoints.length; index++) {
    const left = a.waypoints[index];
    const right = b.waypoints[index];
    const outgoing = index + 1 < a.waypoints.length;
    if (
      left.uuid !== right.uuid ||
      !samePose(left.pose.val, right.pose.val) ||
      left.fixTranslation !== right.fixTranslation ||
      left.fixHeading !== right.fixHeading ||
      (index > 0 && outgoing && left.split !== right.split)
    ) {
      return false;
    }
    if (outgoing) {
      if (
        left.overrideIntervals !== right.overrideIntervals ||
        (left.overrideIntervals && left.intervals !== right.intervals)
      ) {
        return false;
      }
      automaticIntervals ||= !left.overrideIntervals;
    }
  }
  if (
    automaticIntervals &&
    (a.targetDt.val === null || a.targetDt.val !== b.targetDt.val)
  ) {
    return false;
  }
  const left = a.constraints.filter((constraint) => constraint.enabled);
  const right = b.constraints.filter((constraint) => constraint.enabled);
  return (
    left.length === right.length &&
    left.every((constraint, index) =>
      sameConstraint(constraint, right[index], a.waypoints)
    )
  );
}

/**
 * Compare evaluated motion inputs, ignoring expression spelling and edits that
 * do not affect generation. Both inputs must be valid in their current
 * expression contexts. Marker timing must be recomputed separately.
 */
export function sameGenerationInputs(
  a: EvaluatedInput,
  b: EvaluatedInput
): boolean {
  return (
    a.trajectory.uuid === b.trajectory.uuid &&
    sameValue(a.config, b.config) &&
    sameParameters(a.trajectory.params, b.trajectory.params)
  );
}

/**
 * Merge a validated worker result into a freshly evaluated current snapshot.
 * The caller must ensure the current document and expression context have not
 * changed between evaluation and committing this result.
 */
export function mergeGeneratedOutput(
  submitted: EvaluatedInput,
  current: EvaluatedInput,
  generated: TrajectoryFile
): TrajectoryFile | null {
  if (!sameGenerationInputs(submitted, current)) return null;
  if (
    generated.uuid !== submitted.trajectory.uuid ||
    generated.config === null ||
    generated.snapshot === null ||
    generated.output === null ||
    !sameValue(generated.config, submitted.config) ||
    !sameValue(generated.snapshot, submitted.trajectory.params, true) ||
    !sameValue(generated.params, submitted.trajectory.params, true)
  ) {
    throw new Error("Generated output does not match the submitted trajectory");
  }
  const times = generated.output.waypoints;
  if (
    times.length !== submitted.trajectory.params.waypoints.length ||
    times.some((time) => !Number.isFinite(time))
  ) {
    throw new Error(
      "Generated waypoint times do not match the submitted trajectory"
    );
  }
  const result: TrajectoryFile = JSON.parse(JSON.stringify(current.trajectory));
  result.config = JSON.parse(JSON.stringify(generated.config));
  result.snapshot = JSON.parse(JSON.stringify(generated.snapshot));
  result.output = JSON.parse(JSON.stringify(generated.output));
  for (const event of result.events) {
    const index = waypointIndex(event.from.target, result.params.waypoints);
    event.from.targetTime = index === undefined ? null : times[index];
  }
  return result;
}
