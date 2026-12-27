import type { Polygon2D, RobotConfig, TrajectoryFile } from "@choreo/document";
import type { ExpressionLanguageClient } from "@choreo/expression-lsp";

export { mergeGeneratedOutput, sameGenerationInputs } from "./generation.ts";
export type { EvaluatedInput } from "./generation.ts";
export { decodeProgressSamples } from "./progress.ts";

function object(value: unknown): Record<string, unknown> {
  if (typeof value !== "object" || value === null || Array.isArray(value)) {
    throw new Error("Invalid document service response");
  }
  return value as Record<string, unknown>;
}

function positive(value: unknown): value is number {
  return typeof value === "number" && Number.isFinite(value) && value > 0;
}

function polygon(value: unknown): Polygon2D {
  const vertices = object(value).vertices;
  if (!Array.isArray(vertices) || vertices.length < 3) {
    throw new Error("Invalid polygon from document service");
  }
  return {
    vertices: vertices.map((vertex) => {
      const { x, y } = object(vertex);
      if (
        typeof x !== "number" ||
        !Number.isFinite(x) ||
        typeof y !== "number" ||
        !Number.isFinite(y)
      ) {
        throw new Error("Invalid polygon from document service");
      }
      return { x, y };
    })
  };
}

function config(value: unknown): RobotConfig {
  const result = object(value);
  const { driveType, mass, inertia, gearing, radius, cof } = result;
  if (
    (driveType !== "Swerve" && driveType !== "Differential") ||
    !positive(mass) ||
    !positive(inertia) ||
    !positive(gearing) ||
    !positive(radius) ||
    !positive(cof)
  ) {
    throw new Error("Invalid robot config from document service");
  }
  const bumpers = polygon(result.bumpers);
  const { freeSpeed, stallTorque, kT, kV, supplyLimit, statorLimit } = object(
    result.motor
  );
  if (
    !positive(freeSpeed) ||
    !positive(stallTorque) ||
    !positive(kT) ||
    !positive(kV) ||
    !positive(supplyLimit) ||
    !positive(statorLimit)
  ) {
    throw new Error("Invalid motor config from document service");
  }
  const shared = {
    mass,
    inertia,
    gearing,
    radius,
    cof,
    bumpers,
    motor: { freeSpeed, stallTorque, kT, kV, supplyLimit, statorLimit }
  };
  if (driveType === "Differential") {
    const differential = object(result.differential);
    if (
      !keysMatch(result, [
        "driveType",
        "mass",
        "inertia",
        "gearing",
        "radius",
        "cof",
        "differential",
        "bumpers",
        "motor"
      ]) ||
      !keysMatch(differential, ["trackwidth"]) ||
      !positive(differential.trackwidth)
    ) {
      throw new Error("Invalid differential config from document service");
    }
    return {
      ...shared,
      driveType,
      differential: { trackwidth: differential.trackwidth }
    };
  }
  const swerve = object(result.swerve);
  if (
    !keysMatch(result, [
      "driveType",
      "mass",
      "inertia",
      "gearing",
      "radius",
      "cof",
      "swerve",
      "bumpers",
      "motor"
    ]) ||
    !keysMatch(swerve, ["positions"])
  ) {
    throw new Error("Invalid swerve config from document service");
  }
  return {
    ...shared,
    driveType,
    swerve: { positions: polygon(swerve.positions) }
  };
}

function finite(value: unknown): value is number {
  return typeof value === "number" && Number.isFinite(value);
}

function keysMatch(value: Record<string, unknown>, keys: string[]): boolean {
  return (
    Object.keys(value).length === keys.length &&
    keys.every((key) => Object.hasOwn(value, key))
  );
}

function evaluatedValue(value: unknown, field: string): boolean {
  if (["targetDt", "tolerance", "max", "offset"].includes(field)) {
    return finite(value);
  }
  const geometry = object(value);
  if (field === "heading") {
    return keysMatch(geometry, ["radians"]) && finite(geometry.radians);
  }
  if (field === "target") {
    return (
      keysMatch(geometry, ["x", "y"]) &&
      finite(geometry.x) &&
      finite(geometry.y)
    );
  }
  if (field === "pose") {
    const translation = object(geometry.translation);
    const rotation = object(geometry.rotation);
    return (
      keysMatch(geometry, ["translation", "rotation"]) &&
      keysMatch(translation, ["x", "y"]) &&
      keysMatch(rotation, ["radians"]) &&
      finite(translation.x) &&
      finite(translation.y) &&
      finite(rotation.radians)
    );
  }
  return false;
}

function matchesSnapshot(
  original: unknown,
  candidate: unknown,
  mutableValues: ReadonlySet<string>,
  path: string[] = []
): boolean {
  if (mutableValues.has(path.join("/"))) {
    return evaluatedValue(candidate, path[path.length - 2]);
  }
  if (Array.isArray(original)) {
    return (
      Array.isArray(candidate) &&
      original.length === candidate.length &&
      original.every((value, index) =>
        matchesSnapshot(value, candidate[index], mutableValues, [
          ...path,
          String(index)
        ])
      )
    );
  }
  if (original !== null && typeof original === "object") {
    if (
      candidate === null ||
      typeof candidate !== "object" ||
      Array.isArray(candidate)
    ) {
      return false;
    }
    const before = object(original);
    const after = object(candidate);
    const keys = Object.keys(before);
    return (
      keys.length === Object.keys(after).length &&
      keys.every(
        (key) =>
          Object.hasOwn(after, key) &&
          matchesSnapshot(before[key], after[key], mutableValues, [
            ...path,
            key
          ])
      )
    );
  }
  return original === candidate;
}

function trajectoryResponse(
  value: unknown,
  snapshot: unknown,
  mutableValues: ReadonlySet<string>
): value is TrajectoryFile {
  return matchesSnapshot(snapshot, value, mutableValues);
}

export class DocumentExpressionClient {
  constructor(private readonly expression: ExpressionLanguageClient) {}

  async evaluateConfig(signal: AbortSignal): Promise<RobotConfig> {
    return config(
      await this.expression.requestExtension(
        "choreo/evaluateConfig",
        {},
        signal
      )
    );
  }

  async evaluateGeneration(
    trajectory: TrajectoryFile,
    signal: AbortSignal
  ): Promise<{ config: RobotConfig; trajectory: TrajectoryFile }> {
    const snapshot: unknown = JSON.parse(JSON.stringify(trajectory));
    const mutableValues = new Set(["params/targetDt/val"]);
    trajectory.params.waypoints.forEach((_, index) =>
      mutableValues.add(`params/waypoints/${index}/pose/val`)
    );
    trajectory.params.constraints.forEach((constraint, index) => {
      if (!constraint.enabled) return;
      const fields =
        constraint.data.type === "PointAt"
          ? ["target", "heading", "tolerance"]
          : constraint.data.type === "Heading"
            ? ["heading", "tolerance"]
            : constraint.data.type === "StopPoint"
              ? []
              : ["max"];
      fields.forEach((field) =>
        mutableValues.add(`params/constraints/${index}/data/${field}/val`)
      );
    });
    trajectory.events.forEach((event, index) => {
      if (event.enabled) mutableValues.add(`events/${index}/from/offset/val`);
    });
    const result = object(
      await this.expression.requestExtension(
        "choreo/evaluateGeneration",
        { trajectory: JSON.parse(JSON.stringify(snapshot)) },
        signal
      )
    );
    if (!trajectoryResponse(result.trajectory, snapshot, mutableValues)) {
      throw new Error("Invalid trajectory from document service");
    }
    return {
      config: config(result.config),
      trajectory: result.trajectory
    };
  }

  /**
   * Evaluate motion inputs for freshness checking without making unrelated
   * marker drafts block acceptance of a completed solve.
   */
  async evaluateMotion(
    trajectory: TrajectoryFile,
    signal: AbortSignal
  ): Promise<{ config: RobotConfig; trajectory: TrajectoryFile }> {
    const snapshot: TrajectoryFile = JSON.parse(JSON.stringify(trajectory));
    const evaluated = await this.evaluateGeneration(
      { ...snapshot, events: [] },
      signal
    );
    return {
      config: evaluated.config,
      trajectory: { ...evaluated.trajectory, events: snapshot.events }
    };
  }
}
