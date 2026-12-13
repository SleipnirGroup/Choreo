import {
  PROJECT_SCHEMA_VERSION,
  TRAJ_SCHEMA_VERSION,
  type ConstraintData,
  type ConstraintDataTypeMap,
  type Expr,
  type Output,
  type Pose2d,
  type ProjectDocument,
  type RobotConfig,
  type TrajectoryDocument,
  type WpiDifferentialSample,
  type WpiHolonomicSample
} from "../src";

const projectVersion: ProjectDocument["version"] = PROJECT_SCHEMA_VERSION;
const trajectoryVersion: TrajectoryDocument["version"] = TRAJ_SCHEMA_VERSION;
const scalar: Expr = { exp: "x", val: null };
const pose: Expr<Pose2d> = { exp: "Pose()", val: null };
// @ts-expect-error Evaluated scalar values must be numeric or null.
const badScalar: Expr = { exp: "x", val: "x" };
// @ts-expect-error A trajectory must have its required fields.
const incomplete: TrajectoryDocument = { version: TRAJ_SCHEMA_VERSION };

declare const differential: Extract<RobotConfig, { driveType: "Differential" }>;
declare const swerve: Extract<RobotConfig, { driveType: "Swerve" }>;
const trackwidth: number = differential.wheels.differential.trackwidth;
const validConfig: RobotConfig = differential;
// @ts-expect-error Drive type and wheel configuration must agree.
const wrongDrive: RobotConfig = { ...differential, driveType: "Swerve" };
const extraWheels: RobotConfig = {
  ...differential,
  // @ts-expect-error A configuration cannot contain two wheel variants.
  wheels: { ...differential.wheels, swerve: swerve.wheels.swerve }
};
// @ts-expect-error Robot configuration does not permit unknown properties.
const extraProperty: RobotConfig = { ...differential, unexpected: true };

declare const holonomicSample: WpiHolonomicSample;
declare const differentialSample: WpiDifferentialSample;
const baseOutput = { splits: [], waypoints: [], intervals: [] };
const holonomic: Output = {
  ...baseOutput,
  sampleType: "Holonomic",
  trajectory: { samples: [holonomicSample] }
};
const differentialOutput: Output = {
  ...baseOutput,
  sampleType: "Differential",
  trajectory: { samples: [differentialSample] }
};
// @ts-expect-error Differential output requires differential samples.
const wrongSample: Output = {
  ...baseOutput,
  sampleType: "Differential",
  trajectory: { samples: [holonomicSample] }
};

const stop: ConstraintData = { type: "StopPoint" };
const maxVelocity: ConstraintDataTypeMap["MaxLinearVelocity"] = {
  max: scalar
};
// @ts-expect-error Constraint variants require their schema-defined fields.
const invalidConstraint: ConstraintData = { type: "MaxLinearVelocity" };
