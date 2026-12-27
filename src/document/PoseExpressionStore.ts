import { addDisposer, onPatch, types } from "mobx-state-tree";
import type { Expr, Pose2d } from "@choreo/document";

function assertFinite(value: Pose2d | null) {
  if (
    value &&
    (!Number.isFinite(value.translation.x) ||
      !Number.isFinite(value.translation.y) ||
      !Number.isFinite(value.rotation.radians))
  ) {
    throw new Error("Pose value must be finite");
  }
}

export function literalPose(
  x: number,
  y: number,
  heading: number
): Expr<Pose2d> {
  const val = { translation: { x, y }, rotation: { radians: heading } };
  assertFinite(val);
  return { exp: `Pose(${x} m, ${y} m, ${heading} rad)`, val };
}

const PoseExpressionModel = types
  .model("PoseExpressionStore", {
    value: types.frozen<Expr<Pose2d>>()
  })
  .volatile(() => ({ draft: undefined as string | undefined }))
  .views((self) => ({
    get exp() {
      return self.value.exp;
    },
    get val() {
      return self.value.val;
    },
    get serialize(): Expr<Pose2d> {
      return self.value;
    }
  }))
  .actions((self) => ({
    setDraft(source: string | undefined) {
      self.draft = source;
    },
    setSource(source: string) {
      if (self.value.exp !== source) {
        self.value = { ...self.value, exp: source };
      }
    },
    setValue(value: Pose2d | null) {
      assertFinite(value);
      self.value = { ...self.value, val: value };
    },
    deserialize(expression: Expr<Pose2d>) {
      assertFinite(expression.val);
      self.value = expression;
    }
  }))
  .actions((self) => ({
    afterCreate() {
      let previousSource = self.value.exp;
      addDisposer(
        self,
        onPatch(self, (patch) => {
          if (patch.path === "/value" && self.value.exp !== previousSource) {
            previousSource = self.value.exp;
            self.setDraft(undefined);
          }
        })
      );
    }
  }));

export const PoseExpressionStore = types.snapshotProcessor(
  PoseExpressionModel,
  {
    preProcessor: (snapshot: Expr<Pose2d>) => ({ value: snapshot }),
    postProcessor: (snapshot) => snapshot.value
  }
);
