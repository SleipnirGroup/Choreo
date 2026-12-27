import type { ConstraintData } from "../UIData";
import type {
  DriveType,
  Expr as SchemaExpr,
  Parameters,
  Constraint as SchemaConstraint,
  EventMarker,
  Waypoint,
  WaypointID,
  WpiDifferentialSample,
  WpiHolonomicSample
} from "@choreo/document";
export { TRAJ_SCHEMA_VERSION } from "./TrajSchemaVersion";
import { TRAJ_SCHEMA_VERSION } from "./TrajSchemaVersion";
export type Expr = { exp: string; val: number };
export type ExprOrNumber = Expr | number;

export interface Bumper<T extends ExprOrNumber> {
  front: T;
  back: T;
  side: T;
}

export interface Module<T extends ExprOrNumber> {
  x: T;
  y: T;
}

export interface RobotConfig<T extends ExprOrNumber> {
  frontLeft: Module<T>;
  backLeft: Module<T>;
  mass: T;
  inertia: T;
  gearing: T;
  radius: T;
  /// motor rad/s
  vmax: T;
  /// motor N*m
  tmax: T; // N*m
  cof: T;
  bumper: Bumper<T>;
  differentialTrackWidth: T;
}

export interface CodeGenConfig {
  root: string | null;
  genVars: boolean;
  genTrajData: boolean;
  useChoreoLib: boolean;
}

export type { Waypoint } from "@choreo/document";

export interface Constraint extends Pick<
  SchemaConstraint,
  "uuid" | "from" | "to" | "enabled"
> {
  data: ConstraintData;
}

export interface ProgressUpdate {
  type:
    | "swerveTrajectory"
    | "differentialTrajectory"
    | "diagnosticText"
    | "intervalCounts";
  update: WpiHolonomicSample[] | WpiDifferentialSample[] | string | number[];
}

export interface ChoreoPath<T extends ExprOrNumber | SchemaExpr> {
  waypoints: Waypoint[];
  constraints: Constraint[];
  targetDt: T;
}

export type SampleType = Exclude<DriveType, "Mecanum">;
export interface Output {
  config: RobotConfig<number> | null;
  sampleType: SampleType | undefined;
  waypoints: number[];
  intervals: number[];
  samples: WpiHolonomicSample[] | WpiDifferentialSample[];
  splits: number[];
}

export interface Trajectory {
  name: string;
  version: typeof TRAJ_SCHEMA_VERSION;
  params: ChoreoPath<SchemaExpr>;
  snapshot: Parameters | null;
  trajectory: Output;
  events: EventMarker[];
}

export type { EventMarker, EventMarkerData } from "@choreo/document";

export type FieldJSON = {
  game: string;

  "field-image": string;
  "size-pixels": [number, number];

  "field-corners": {
    "top-left": [number, number];

    "bottom-right": [number, number];
  };

  "field-size": [number, number];

  "field-unit": "meter" | "foot" | "inch";
  // (0,_) means X origin is on left side.
  // (_, 0) means Y origin is on bottom
  // (1,_) means X origin is on right side.
  // (_, 1) means Y origin is on top
  "origin-fraction": [number, number];
};
export interface CustomFieldData {
  fieldImageBase64: string;
  fieldJson: FieldJSON;
  fieldJSONRelativePath: string | undefined;
}
