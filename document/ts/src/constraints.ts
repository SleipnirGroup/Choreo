import type { ConstraintVariant } from "./generated";

export type ConstraintData = ConstraintVariant;
export type ConstraintKey = ConstraintData["type"];
export type ConstraintDataTypeMap = {
  [Name in ConstraintKey]: Omit<
    Extract<ConstraintData, { type: Name }>,
    "type"
  >;
};
