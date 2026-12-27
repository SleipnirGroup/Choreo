import { types } from "mobx-state-tree";
import type { Expr } from "@choreo/document";

export const ScalarExpressionStore = types
  .model("ScalarExpressionStore", {
    kind: types.optional(types.literal("scalar"), "scalar"),
    exp: types.string,
    val: types.maybeNull(types.number)
  })
  .views((self) => ({
    get serialize(): Expr {
      return { exp: self.exp, val: self.val };
    }
  }))
  .actions((self) => ({
    setSource(source: string) {
      self.exp = source;
    },
    setValue(value: number | null) {
      if (value !== null && !Number.isFinite(value)) {
        throw new Error("Expression value must be finite");
      }
      self.val = value;
    },
    deserialize(expression: Expr) {
      self.exp = expression.exp;
      self.val = expression.val;
    }
  }));
