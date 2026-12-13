import type { Constraint, Expr as ScalarExpr } from "./generated";

export { PROJECT_SCHEMA_VERSION } from "./ProjectSchemaVersion";
export { TRAJ_SCHEMA_VERSION } from "./TrajSchemaVersion";
export type {
  ConstraintData,
  ConstraintDataTypeMap,
  ConstraintKey
} from "./constraints";
export type * from "./generated";
export type {
  WpiTranslation2D as Translation2d,
  WpiRotation2D as Rotation2d,
  WpiPose2D as Pose2d,
  Polygon2D as Polygon2d,
  Rectangle2D as Rectangle2d,
  RobotConfig as ServerRobotConfig,
  CodeGenConfig as ServerCodeGenConfig,
  Constraint as ServerConstraintDocument,
  EventMarker as ServerEventMarkerDocument,
  WpiHolonomicSample as ServerTrajectorySample,
  WpiDifferentialSample as DifferentialTrajectorySample,
  Waypoint as ServerWaypoint,
  ProjectFile as ProjectDocument,
  TrajectoryFile as TrajectoryDocument,
  Parameters as TrajectoryParameters,
  Output as TrajectoryOutput
} from "./generated";

export type Expr<Value = number> = Omit<ScalarExpr, "val"> & {
  val: Value | null;
};
export type WaypointID = Constraint["from"];
