import { types } from "mobx-state-tree";
import type { Expr, Translation2d } from "@choreo/document";

export const TranslationExpressionStore = types
  .model("TranslationExpressionStore", {
    kind: types.optional(types.literal("translation"), "translation"),
    exp: types.string,
    val: types.maybeNull(types.frozen<Translation2d>())
  })
  .volatile(() => ({ draft: undefined as string | undefined }))
  .views((self) => ({
    get serialize(): Expr<Translation2d> {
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
    setValue(value: Translation2d | null) {
      if (value && (!Number.isFinite(value.x) || !Number.isFinite(value.y))) {
        throw new Error("Translation value must be finite");
      }
      self.val = value;
    },
    deserialize(expression: Expr<Translation2d>) {
      self.exp = expression.exp;
      self.val = expression.val;
    }
  }));
