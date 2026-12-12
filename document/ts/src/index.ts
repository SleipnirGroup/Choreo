import type { ConstraintData } from "./constraints";

export { PROJECT_SCHEMA_VERSION } from "./ProjectSchemaVersion";
export { TRAJ_SCHEMA_VERSION } from "./TrajSchemaVersion";
export type {
  ConstraintData,
  ConstraintDataTypeMap,
  ConstraintKey
} from "./constraints";

export type Expr<Value = number> = { exp: string; val: Value | null };
export type Translation2d = { x: number; y: number };
export type Rotation2d = { radians: number };
export type Pose2d = {
  translation: Translation2d;
  rotation: Rotation2d;
};
export type Polygon2d = { vertices: Translation2d[] };
export type Rectangle2d = { center: Pose2d; xWidth: number; yWidth: number };
export type DriveType = "Swerve" | "Differential" | "Mecanum";
export type WaypointID = { uuid: string } | "first" | "last";

export interface ServerRobotConfig {
  driveType: DriveType;
  mass: number;
  inertia: number;
  gearing: number;
  radius: number;
  cof: number;
  wheels:
    | {
        swerve: { positions: Polygon2d };
        differential?: never;
        mecanum?: never;
      }
    | { differential: { trackwidth: number }; swerve?: never; mecanum?: never }
    | {
        mecanum: { positions: Rectangle2d };
        swerve?: never;
        differential?: never;
      };
  bumpers: Polygon2d;
  motor: {
    freeSpeed: number;
    stallTorque: number;
    kT: number;
    kV: number;
    supplyLimit: number;
    statorLimit: number;
  };
}

export interface ServerCodeGenConfig {
  root: string;
  language: "Java" | "C++" | "Python";
  namespace?: string;
  genVars: boolean;
  genTrajData: boolean;
  useChoreoLib?: boolean;
}

export interface ProjectDocument {
  uuid: string;
  name: string;
  version: 4;
  fieldId: string;
  variablesFile: string;
  config: ServerRobotConfig | null;
  codegen: ServerCodeGenConfig | null;
}

export interface ServerConstraintDocument {
  uuid: string;
  from: WaypointID;
  to?: WaypointID;
  data: ConstraintData;
  enabled: boolean;
}

export interface ServerEventMarkerDocument {
  uuid: string;
  name: string;
  from: {
    target: WaypointID;
    targetTime: number | null;
    offset: Expr;
  };
  enabled: boolean;
}

export interface ServerTrajectorySample {
  time: number;
  pose: Pose2d;
  velocity: { vx: number; vy: number; omega: number };
  acceleration: { ax: number; ay: number; alpha: number };
}

export interface DifferentialTrajectorySample extends ServerTrajectorySample {
  leftVelocity: number;
  rightVelocity: number;
}

export interface ServerWaypoint {
  uuid: string;
  pose: Expr<Pose2d>;
  intervals: number;
  split: boolean;
  fixTranslation: boolean;
  fixHeading: boolean;
  overrideIntervals: boolean;
}

export interface TrajectoryParameters {
  waypoints: ServerWaypoint[];
  constraints: ServerConstraintDocument[];
  targetDt: Expr;
}

export type TrajectoryOutput = {
  splits: number[];
  waypoints: number[];
  intervals: number[];
} & (
  | {
      sampleType: "Holonomic";
      trajectory: { samples: ServerTrajectorySample[] };
    }
  | {
      sampleType: "Differential";
      trajectory: { samples: DifferentialTrajectorySample[] };
    }
);

export interface TrajectoryDocument {
  uuid: string;
  name: string;
  version: 4;
  config: ServerRobotConfig | null;
  params: TrajectoryParameters;
  snapshot: TrajectoryParameters | null;
  output: TrajectoryOutput | null;
  events: ServerEventMarkerDocument[];
}
