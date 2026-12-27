import { Instance, types } from "mobx-state-tree";
import type {
  Output as TrajectoryOutput,
  WpiDifferentialSample,
  WpiHolonomicSample
} from "@choreo/document";
import { SampleType, Output, RobotConfig } from "../schema/DocumentTypes";

function isDifferentialSample(
  sample: WpiHolonomicSample | WpiDifferentialSample
): sample is WpiDifferentialSample {
  return (
    "leftVelocity" in sample &&
    typeof sample.leftVelocity === "number" &&
    "rightVelocity" in sample &&
    typeof sample.rightVelocity === "number"
  );
}

// When adding new fields, consult
// https://choreo.autos/contributing/schema-upgrade/
// to see all the places that change with every schema upgrade.
export const ChoreoTrajectoryStore = types
  .model("ChoreoTrajectoryStore", {
    config: types.maybeNull(types.frozen<RobotConfig<number>>()),
    sampleType: types.maybe(types.frozen<SampleType>()),
    waypoints: types.frozen<number[]>(),
    intervals: types.optional(types.frozen<number[]>(), []),
    samples: types.frozen<WpiHolonomicSample[] | WpiDifferentialSample[]>(),
    splits: types.frozen<number[]>(),
    hasOutput: false
  })
  .views((self) => ({
    get fullTrajectory(): WpiHolonomicSample[] | WpiDifferentialSample[] {
      return self.samples;
    },
    get isSwerve(): boolean {
      return self.sampleType === "Swerve";
    },
    get isDifferential(): boolean {
      return self.sampleType === "Differential";
    },
    // 01234567
    // ...
    //   ...
    //     ...
    // 0 = 0,0
    // 1 0,1
    // 2 1,0
    // 3,1,1
    // 4,2,0,
    // 5,2,1,
    // 6,2,2
    // the last interval of a section is considered the first interval of the next
    getIdxOfFullTrajectory(
      indexRemaining: number
    ): [number, number] | undefined {
      if (self.samples.length === 0) {
        return undefined;
      }
      if (self.splits.length === 0) {
        return [0, indexRemaining];
      }
      let sect = 0;
      // intentionally goes past valid index
      for (; sect <= self.splits.length; sect++) {
        const prevSplit = self.splits[sect - 1] ?? 0;
        if (prevSplit <= indexRemaining) {
          const nextSplit = self.splits[sect];

          if (nextSplit === undefined || nextSplit > indexRemaining) {
            return [sect, indexRemaining - prevSplit];
          }
        }
      }
      return [0, indexRemaining];
    },
    getTotalTimeSeconds(): number {
      if (self.samples.length === 0) {
        return 0;
      }
      const last = self.samples[self.samples.length - 1];
      return last.time;
    },
    get serialize(): Output {
      return {
        config: self.config,
        sampleType: self.sampleType,
        waypoints: self.waypoints,
        intervals: self.intervals,
        samples: self.samples,
        splits: self.splits
      };
    },
    get fileOutput(): TrajectoryOutput | null {
      if (!self.hasOutput) return null;
      if (self.sampleType === "Swerve") {
        return {
          sampleType: "Holonomic",
          waypoints: self.waypoints,
          intervals: self.intervals,
          splits: self.splits,
          trajectory: { samples: self.samples }
        };
      }
      if (self.sampleType === "Differential") {
        const samples: (WpiHolonomicSample | WpiDifferentialSample)[] =
          self.samples;
        if (!samples.every(isDifferentialSample)) {
          throw new Error("Differential output contains incompatible samples");
        }
        return {
          sampleType: "Differential",
          waypoints: self.waypoints,
          intervals: self.intervals,
          splits: self.splits,
          trajectory: { samples }
        };
      }
      throw new Error("Generated output is missing its sample type");
    }
  }))
  .actions((self) => ({
    deserialize(ser: Output) {
      self.config = ser.config ?? null;
      self.sampleType = ser.sampleType;
      self.waypoints = ser.waypoints;
      self.intervals = ser.intervals;
      self.splits = ser.splits;
      self.samples = ser.samples;
      self.hasOutput = ser.sampleType !== undefined;
    },
    deserializeFileOutput(output: TrajectoryOutput | null) {
      self.hasOutput = output !== null;
      self.config = null;
      self.sampleType =
        output === null
          ? undefined
          : output.sampleType === "Holonomic"
            ? "Swerve"
            : "Differential";
      self.waypoints = output?.waypoints ?? [];
      self.intervals = output?.intervals ?? [];
      self.splits = output?.splits ?? [];
      self.samples = output?.trajectory.samples ?? [];
    },
    setSwerveSamples(samples: WpiHolonomicSample[]) {
      self.sampleType = "Swerve";
      self.samples = samples;
    },
    setDifferentialSamples(samples: WpiDifferentialSample[]) {
      self.sampleType = "Differential";
      self.samples = samples;
    },
    setSplits(splits: number[]) {
      self.splits = splits;
    },
    setWaypoints(waypoints: number[]) {
      self.waypoints = waypoints;
    },
    setIntervals(intervals: number[]) {
      self.intervals = intervals;
    }
  }));

export type IChoreoTrajectoryStore = Instance<typeof ChoreoTrajectoryStore>;
