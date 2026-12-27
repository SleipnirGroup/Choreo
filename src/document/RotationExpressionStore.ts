import { types } from "mobx-state-tree";
import type { Expr, Rotation2d } from "@choreo/document";

export const RotationExpressionStore = types
  .model("RotationExpressionStore", {
    kind: types.optional(types.literal("rotation"), "rotation"),
    exp: types.string,
    val: types.maybeNull(types.frozen<Rotation2d>())
  })
  .volatile(() => ({ draft: undefined as string | undefined }))
  .views((self) => ({
    get serialize(): Expr<Rotation2d> {
      return { exp: self.exp, val: self.val };
    }
  }))
  .actions((self) => ({
    setDraft(source: string | undefined) {
      self.draft = source;
    },
    setSource(source: string) {
      self.exp = source;
    },
    setValue(value: Rotation2d | null) {
      if (value && !Number.isFinite(value.radians)) {
        throw new Error("Rotation value must be finite");
      }
      self.val = value;
    },
    deserialize(expression: Expr<Rotation2d>) {
      self.exp = expression.exp;
      self.val = expression.val;
    }
  }));
