import { types, getEnv, Instance } from "mobx-state-tree";
import type {
  WpiDifferentialSample,
  WpiHolonomicSample
} from "@choreo/document";
import { Env } from "../DocumentManager";
import { SavingState } from "../UIStateStore";

export const PathUIStore = types
  .model("PathUIStore", {
    visibleWaypointsStart: types.number,
    visibleWaypointsEnd: types.number,
    generationProgress: types.frozen<
      Array<WpiHolonomicSample> | Array<WpiDifferentialSample>
    >([]),
    generating: false,
    generationIterationNumber: 0,
    upToDate: false,
    savingState: types.enumeration<SavingState>(Object.values(SavingState))
  })
  .actions((self) => ({
    setSavingState(state: SavingState) {
      getEnv<Env>(self).withoutUndo(() => {
        self.savingState = state;
      });
    },
    setUpToDate(upToDate: boolean) {
      getEnv<Env>(self).withoutUndo(() => {
        self.upToDate = upToDate;
      });
    },
    setVisibleWaypointsStart(start: number) {
      if (start <= self.visibleWaypointsEnd) {
        self.visibleWaypointsStart = start;
      }
    },
    setVisibleWaypointsEnd(end: number) {
      if (end >= self.visibleWaypointsStart) {
        self.visibleWaypointsEnd = end;
      }
    },
    setIterationNumber(it: number) {
      getEnv<Env>(self).withoutUndo(() => {
        self.generationIterationNumber = it;
      });
    },
    setInProgressTrajectory(
      trajectory: Array<WpiHolonomicSample> | Array<WpiDifferentialSample>
    ) {
      getEnv<Env>(self).withoutUndo(() => {
        self.generationProgress = trajectory;
      });
    },
    setGenerating(generating: boolean) {
      getEnv<Env>(self).withoutUndo(() => {
        self.generating = generating;
      });
    }
  }));

export type IPathUIStore = Instance<typeof PathUIStore>;
