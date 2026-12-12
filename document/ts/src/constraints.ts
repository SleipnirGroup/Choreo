import type { Expr, Rotation2d, Translation2d } from "./index";

export type ConstraintDataTypeMap = {
  StopPoint: Record<never, never>;
  MaxLinearVelocity: { max: Expr };
  MaxLinearAcceleration: { max: Expr };
  MaxAngularVelocity: { max: Expr };
  PointAt: {
    target: Expr<Translation2d>;
    tolerance: Expr;
    heading: Expr<Rotation2d>;
  };
  Heading: { heading: Expr<Rotation2d>; tolerance: Expr };
};

export type ConstraintKey = keyof ConstraintDataTypeMap;
export type ConstraintData = {
  [Name in ConstraintKey]: { type: Name } & ConstraintDataTypeMap[Name];
}[ConstraintKey];
