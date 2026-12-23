/* Generated from document JSON schemas. Do not edit by hand. */

/**
 * Root schema hub exposing the project, trajectory, and progress schemas so generators can materialize the full type set.
 */
export type ChoreoDocumentSchema =
  | ProjectFile
  | TrajectoryFile
  | ProgressUpdateMessage;
/**
 * Cached evaluated robot configuration. The config namespace in the standalone variables document is authoritative; this value may be stale.
 */
export type RobotConfig = {
  /**
   * The drive topology of the robot.
   */
  driveType: "Swerve" | "Differential" | "Mecanum";
  /**
   * Robot mass (kg)
   */
  mass: number;
  /**
   * Moment of inertia (kg·m²)
   */
  inertia: number;
  /**
   * Motor-to-wheel gear ratio (dimensionless)
   */
  gearing: number;
  /**
   * Wheel radius (m)
   */
  radius: number;
  /**
   * Wheel coefficient of friction (dimensionless)
   */
  cof: number;
  /**
   * Exactly one drive-type-specific wheel configuration, matching driveType.
   */
  wheels: DifferentialWheels | SwerveWheels | MecanumWheels;
  bumpers: Polygon2D1;
  motor: MotorConfig;
} & RobotConfig1;
export type RobotConfig1 =
  | {
      driveType: "Differential";
      wheels: DifferentialWheels;
    }
  | {
      driveType: "Swerve";
      wheels: SwerveWheels;
    }
  | {
      driveType: "Mecanum";
      wheels: MecanumWheels;
    };
/**
 * A stable persisted UUID in canonical 8-4-4-4-12 hexadecimal form.
 */
export type UUID = string;
/**
 * A typed constraint; discriminated by the 'type' string field.
 */
export type ConstraintVariant =
  | StopPoint
  | PointAt
  | MaxLinearVelocity
  | MaxLinearAcceleration
  | MaxAngularVelocity
  | HeadingConstraint;
/**
 * A generated trajectory, tagged by sample format rather than drive type.
 */
export type Output = {
  /**
   * Sample format discriminator; swerve and mecanum use Holonomic.
   */
  sampleType: "Holonomic" | "Differential";
  /**
   * Trajectory timestamps (s) in generation-snapshot waypoint order.
   *
   * @minItems 2
   */
  waypoints: number[];
  /**
   * Interval counts used by the last generation, in snapshot segment order; one per adjacent waypoint pair.
   *
   * @minItems 1
   */
  intervals: number[];
  /**
   * Sample indices at which trajectory splits begin.
   */
  splits: number[];
  /**
   * WPILib trajectory samples matching sampleType.
   */
  trajectory: {};
} & Output1;
export type Output1 =
  | {
      sampleType: "Holonomic";
      trajectory: WpiHolonomicTrajectory;
    }
  | {
      sampleType: "Differential";
      trajectory: WpiDifferentialTrajectory;
    };
/**
 * All supported JSON progress update messages emitted by the C++ generator.
 */
export type ProgressUpdateMessage =
  | IncompleteTrajectoryProgressMessage
  | DiagnosticProgressMessage
  | ErrorProgressMessage
  | CompleteTrajectoryProgressMessage;
/**
 * The drive topology of the robot.
 */
export type DriveType = "Swerve" | "Differential" | "Mecanum";

/**
 * Contents of a .chor project file. The standalone variables document is authoritative for variables and config declarations.
 */
export interface ProjectFile {
  /**
   * A stable persisted UUID in canonical 8-4-4-4-12 hexadecimal form.
   */
  uuid: string;
  name: string;
  /**
   * File format version
   */
  version: 4;
  /**
   * Symbolic field identifier resolved against the installed Choreo field catalog.
   */
  fieldId: string;
  /**
   * Path to a .chex (Choreo Expressions) variables document, relative to and contained within the project directory. Choreo validates containment.
   */
  variablesFile: string;
  /**
   * Last evaluated robot config cache, or null if unavailable. Its drive type is derived from the variables document.
   */
  config: RobotConfig | null;
  codegen: CodeGenConfig | null;
}
export interface DifferentialWheels {
  differential: {
    /**
     * Distance between the left and right wheel contact patches (m)
     */
    trackwidth: number;
  };
  swerve?: never;
  mecanum?: never;
}
export interface SwerveWheels {
  swerve: {
    positions: Polygon2D;
  };
  differential?: never;
  mecanum?: never;
}
/**
 * An evaluated polygon with ordered vertices in metres. Polygon(Rectangle(...)) uses clockwise rectangle-local order (+x,+y), (+x,-y), (-x,-y), (-x,+y). This is not a WPILib class, but a Choreo-specific extension.
 */
export interface Polygon2D {
  vertices: WpiTranslation2D[];
}
/**
 * WPILib Translation2d in metres.
 */
export interface WpiTranslation2D {
  /**
   * X position (m)
   */
  x: number;
  /**
   * Y position (m)
   */
  y: number;
}
export interface MecanumWheels {
  mecanum: {
    positions: Rectangle2D;
  };
  differential?: never;
  swerve?: never;
}
/**
 * WPILib Rectangle2d with a center pose and width/height.
 */
export interface Rectangle2D {
  center: WpiPose2D;
  /**
   * Width along the local x axis (m)
   */
  xWidth: number;
  /**
   * Width along the local y axis (m)
   */
  yWidth: number;
}
/**
 * WPILib Pose2d with translation and rotation.
 */
export interface WpiPose2D {
  translation: WpiTranslation2D;
  rotation: WpiRotation2D;
}
/**
 * WPILib Rotation2d in radians.
 */
export interface WpiRotation2D {
  /**
   * Rotation angle (rad)
   */
  radians: number;
}
/**
 * An evaluated polygon with ordered vertices in metres. Polygon(Rectangle(...)) uses clockwise rectangle-local order (+x,+y), (+x,-y), (-x,-y), (-x,+y). This is not a WPILib class, but a Choreo-specific extension.
 */
export interface Polygon2D1 {
  vertices: WpiTranslation2D[];
}
/**
 * Drivetrain motor model parameters.
 */
export interface MotorConfig {
  /**
   * No-load speed (rad/s)
   */
  freeSpeed: number;
  /**
   * Stall torque (N·m)
   */
  stallTorque: number;
  /**
   * Torque constant (N·m/A)
   */
  kT: number;
  /**
   * Back-EMF constant (V·s/rad)
   */
  kV: number;
  /**
   * Supply current limit (A)
   */
  supplyLimit: number;
  /**
   * Stator current limit (A)
   */
  statorLimit: number;
}
/**
 * Code generation settings stored in the project file.
 */
export interface CodeGenConfig {
  /**
   * Output root relative to the project directory; it may be outside that directory.
   */
  root: string;
  /**
   * The single selected code-generation target language.
   */
  language: "Java" | "C++" | "Python";
  /**
   * Optional explicit Java package or C++ namespace when it cannot be inferred from the output path; in Python, wraps generated classes in nested namespace classes.
   */
  namespace?: string;
  /**
   * Generate named variable accessors.
   */
  genVars: boolean;
  /**
   * Generate data objects with details on each trajectory.
   */
  genTrajData: boolean;
  /**
   * Include optional ChoreoLib-specific trajectory helpers; omitted means disabled.
   */
  useChoreoLib?: boolean;
}
/**
 * Contents of a .traj file: a single named trajectory with its parameters and events.
 */
export interface TrajectoryFile {
  /**
   * A stable persisted UUID in canonical 8-4-4-4-12 hexadecimal form.
   */
  uuid: string;
  name: string;
  /**
   * File format version
   */
  version: 4;
  /**
   * Robot config snapshot used when the trajectory was generated; null if not stored.
   */
  config: RobotConfig | null;
  /**
   * Frozen parameter snapshot from the last generation run; null if not generated yet.
   */
  snapshot: Parameters | null;
  params: Parameters1;
  /**
   * Generated trajectory output; null if not yet generated.
   */
  output: Output | null;
  events: EventMarker[];
}
/**
 * Trajectory parameters: waypoints, constraints, and target time step.
 */
export interface Parameters {
  waypoints: Waypoint[];
  constraints: Constraint[];
  targetDt: Expr5;
}
/**
 * A trajectory waypoint with pose and optimization hints.
 */
export interface Waypoint {
  /**
   * A stable persisted UUID in canonical 8-4-4-4-12 hexadecimal form.
   */
  uuid: string;
  pose: PoseExpr;
  /**
   * Saved manual interval count for the next segment; used when overrideIntervals is true.
   */
  intervals: number;
  /**
   * Start a new trajectory split here without requiring a stop. Ignored at the first and last waypoints.
   */
  split: boolean;
  /**
   * Constrain XY position exactly during optimization
   */
  fixTranslation: boolean;
  /**
   * Constrain heading exactly during optimization
   */
  fixHeading: boolean;
  /**
   * Use the saved manual interval count instead of auto-selection; ignored on the last waypoint.
   */
  overrideIntervals: boolean;
}
/**
 * A geometry expression evaluated to a 2D pose.
 */
export interface PoseExpr {
  exp: string;
  val: WpiPose2D | null;
}
/**
 * A typed constraint applied at or between waypoints.
 */
export interface Constraint {
  /**
   * A stable persisted UUID in canonical 8-4-4-4-12 hexadecimal form.
   */
  uuid: string;
  /**
   * Identifies a waypoint by UUID or by a first/last sentinel string.
   */
  from:
    | {
        uuid: UUID;
      }
    | "first"
    | "last";
  /**
   * Identifies a waypoint by UUID or by a first/last sentinel string.
   */
  to?:
    | {
        uuid: UUID;
      }
    | "first"
    | "last";
  data: ConstraintVariant;
  enabled: boolean;
}
/**
 * Constraint: zero linear and angular velocity at a waypoint.
 */
export interface StopPoint {
  type: "StopPoint";
}
/**
 * Constraint: point a robot-local heading vector at a field point.
 */
export interface PointAt {
  type: "PointAt";
  target: TranslationExpr;
  tolerance: Expr;
  heading: RotationExpr;
}
/**
 * A geometry expression evaluated to a 2D translation.
 */
export interface TranslationExpr {
  exp: string;
  val: WpiTranslation2D | null;
}
/**
 * A scalar expression and its last valid numeric value in SI base units, or null if none exists.
 */
export interface Expr {
  /**
   * Expression string (e.g. '1.5 kg', '90 deg')
   */
  exp: string;
  /**
   * Last valid SI base-unit value, or null if unavailable. It may be stale.
   */
  val: number | null;
}
/**
 * A geometry expression evaluated to a 2D rotation.
 */
export interface RotationExpr {
  exp: string;
  val: WpiRotation2D | null;
}
/**
 * Constraint: maximum linear speed along the path.
 */
export interface MaxLinearVelocity {
  type: "MaxLinearVelocity";
  max: Expr1;
}
/**
 * A scalar expression and its last valid numeric value in SI base units, or null if none exists.
 */
export interface Expr1 {
  /**
   * Expression string (e.g. '1.5 kg', '90 deg')
   */
  exp: string;
  /**
   * Last valid SI base-unit value, or null if unavailable. It may be stale.
   */
  val: number | null;
}
/**
 * Constraint: maximum linear acceleration magnitude.
 */
export interface MaxLinearAcceleration {
  type: "MaxLinearAcceleration";
  max: Expr2;
}
/**
 * A scalar expression and its last valid numeric value in SI base units, or null if none exists.
 */
export interface Expr2 {
  /**
   * Expression string (e.g. '1.5 kg', '90 deg')
   */
  exp: string;
  /**
   * Last valid SI base-unit value, or null if unavailable. It may be stale.
   */
  val: number | null;
}
/**
 * Constraint: maximum rotational speed.
 */
export interface MaxAngularVelocity {
  type: "MaxAngularVelocity";
  max: Expr3;
}
/**
 * A scalar expression and its last valid numeric value in SI base units, or null if none exists.
 */
export interface Expr3 {
  /**
   * Expression string (e.g. '1.5 kg', '90 deg')
   */
  exp: string;
  /**
   * Last valid SI base-unit value, or null if unavailable. It may be stale.
   */
  val: number | null;
}
/**
 * Constraint: robot heading must stay within tolerance of a target angle.
 */
export interface HeadingConstraint {
  type: "Heading";
  heading: RotationExpr1;
  tolerance: Expr4;
}
/**
 * A geometry expression evaluated to a 2D rotation.
 */
export interface RotationExpr1 {
  exp: string;
  val: WpiRotation2D | null;
}
/**
 * A scalar expression and its last valid numeric value in SI base units, or null if none exists.
 */
export interface Expr4 {
  /**
   * Expression string (e.g. '1.5 kg', '90 deg')
   */
  exp: string;
  /**
   * Last valid SI base-unit value, or null if unavailable. It may be stale.
   */
  val: number | null;
}
/**
 * A scalar expression and its last valid numeric value in SI base units, or null if none exists.
 */
export interface Expr5 {
  /**
   * Expression string (e.g. '1.5 kg', '90 deg')
   */
  exp: string;
  /**
   * Last valid SI base-unit value, or null if unavailable. It may be stale.
   */
  val: number | null;
}
/**
 * Trajectory parameters: waypoints, constraints, and target time step.
 */
export interface Parameters1 {
  waypoints: Waypoint[];
  constraints: Constraint[];
  targetDt: Expr5;
}
/**
 * WPILib HolonomicTrajectory JSON sample container.
 */
export interface WpiHolonomicTrajectory {
  samples: WpiHolonomicSample[];
}
/**
 * wpi::math::HolonomicSample serialized as JSON.
 */
export interface WpiHolonomicSample {
  /**
   * Sample timestamp relative to trajectory start (s)
   */
  time: number;
  pose: WpiPose2D1;
  velocity: WpiChassisVelocities;
  acceleration: WpiChassisAccelerations;
}
/**
 * WPILib Pose2d with translation and rotation.
 */
export interface WpiPose2D1 {
  translation: WpiTranslation2D;
  rotation: WpiRotation2D;
}
/**
 * WPILib ChassisVelocities in field coordinates.
 */
export interface WpiChassisVelocities {
  /**
   * X velocity (m/s)
   */
  vx: number;
  /**
   * Y velocity (m/s)
   */
  vy: number;
  /**
   * Angular velocity (rad/s)
   */
  omega: number;
}
/**
 * WPILib ChassisAccelerations in field coordinates.
 */
export interface WpiChassisAccelerations {
  /**
   * X acceleration (m/s^2)
   */
  ax: number;
  /**
   * Y acceleration (m/s^2)
   */
  ay: number;
  /**
   * Angular acceleration (rad/s^2)
   */
  alpha: number;
}
/**
 * WPILib DifferentialTrajectory JSON sample container.
 */
export interface WpiDifferentialTrajectory {
  samples: WpiDifferentialSample[];
}
/**
 * wpi::math::DifferentialSample serialized as JSON.
 */
export interface WpiDifferentialSample {
  /**
   * Sample timestamp relative to trajectory start (s)
   */
  time: number;
  pose: WpiPose2D2;
  velocity: WpiChassisVelocities;
  acceleration: WpiChassisAccelerations;
  /**
   * Left wheel speed (m/s)
   */
  leftVelocity: number;
  /**
   * Right wheel speed (m/s)
   */
  rightVelocity: number;
}
/**
 * WPILib Pose2d with translation and rotation.
 */
export interface WpiPose2D2 {
  translation: WpiTranslation2D;
  rotation: WpiRotation2D;
}
/**
 * A named event placed at a time on the trajectory.
 */
export interface EventMarker {
  /**
   * A stable persisted UUID in canonical 8-4-4-4-12 hexadecimal form.
   */
  uuid: string;
  /**
   * Trimmed, case-sensitive event name; duplicate names are allowed.
   */
  name: string;
  from: EventMarkerData;
  enabled: boolean;
}
/**
 * Timing information anchoring an event marker to the trajectory.
 */
export interface EventMarkerData {
  /**
   * Identifies a waypoint by UUID or by a first/last sentinel string.
   */
  target:
    | {
        uuid: UUID;
      }
    | "first"
    | "last";
  /**
   * Cached target waypoint time for the stored generated output (s), or null if unavailable.
   */
  targetTime: number | null;
  offset: Expr6;
}
/**
 * A scalar expression and its last valid numeric value in SI base units, or null if none exists.
 */
export interface Expr6 {
  /**
   * Expression string (e.g. '1.5 kg', '90 deg')
   */
  exp: string;
  /**
   * Last valid SI base-unit value, or null if unavailable. It may be stale.
   */
  val: number | null;
}
/**
 * Progress event carrying an incomplete trajectory sample update encoded as a WPILib struct-array base64 blob.
 */
export interface IncompleteTrajectoryProgressMessage {
  version: 1;
  event: "incompleteTrajectory";
  driveType: DriveType;
  sampleCount: number;
  /**
   * WPILib struct type string (e.g. struct:HolonomicSample).
   */
  sampleStructType: string;
  /**
   * WPILib struct size in bytes for one sample.
   */
  sampleStructSize: number;
  /**
   * Base64-encoded packed WPILib struct-array bytes for the samples.
   */
  samplesBase64: string;
}
/**
 * Progress event carrying diagnostic text.
 */
export interface DiagnosticProgressMessage {
  version: 1;
  event: "diagnostic";
  payload: {
    text: string;
  };
}
/**
 * Progress event carrying an error message.
 */
export interface ErrorProgressMessage {
  version: 1;
  event: "error";
  payload: {
    message: string;
  };
}
/**
 * Progress event carrying the final generated trajectory file JSON payload.
 */
export interface CompleteTrajectoryProgressMessage {
  version: 1;
  event: "completeTrajectory";
  payload: {
    /**
     * Serialized TrajectoryFile JSON string.
     */
    trajectoryFile: string;
  };
}
