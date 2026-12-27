import type {
  IncompleteTrajectoryProgressMessage,
  WpiDifferentialSample,
  WpiHolonomicSample
} from "@choreo/document";

type ProgressSamples =
  | { sampleType: "Holonomic"; samples: WpiHolonomicSample[] }
  | { sampleType: "Differential"; samples: WpiDifferentialSample[] };

/** Decode a validated WPILib struct-array progress update. */
export function decodeProgressSamples(
  progress: IncompleteTrajectoryProgressMessage
): ProgressSamples {
  const differential = progress.driveType === "Differential";
  const structType = differential
    ? "struct:DifferentialSample"
    : "struct:HolonomicSample";
  const structSize = differential ? 96 : 80;
  if (
    (progress.driveType !== "Swerve" && !differential) ||
    progress.sampleStructType !== structType ||
    progress.sampleStructSize !== structSize ||
    !Number.isSafeInteger(progress.sampleCount) ||
    progress.sampleCount < 0 ||
    progress.sampleCount > Math.floor((64 * 1024 * 1024) / structSize) ||
    !/^(?:[A-Za-z0-9+/]{4})*(?:[A-Za-z0-9+/]{2}==|[A-Za-z0-9+/]{3}=)?$/.test(
      progress.samplesBase64
    )
  ) {
    throw new Error("Invalid generator sample progress");
  }
  const binary = atob(progress.samplesBase64);
  if (
    binary.length !== progress.sampleCount * structSize ||
    btoa(binary) !== progress.samplesBase64
  ) {
    throw new Error("Invalid generator sample progress");
  }
  const bytes = Uint8Array.from(binary, (character) => character.charCodeAt(0));
  const view = new DataView(bytes.buffer);
  const value = (offset: number) => {
    const number = view.getFloat64(offset, true);
    if (!Number.isFinite(number)) {
      throw new Error("Non-finite generator progress sample");
    }
    return number;
  };
  const samples = Array.from({ length: progress.sampleCount }, (_, index) => {
    const base = index * structSize;
    return {
      time: value(base),
      pose: {
        translation: { x: value(base + 8), y: value(base + 16) },
        rotation: { radians: value(base + 24) }
      },
      velocity: {
        vx: value(base + 32),
        vy: value(base + 40),
        omega: value(base + 48)
      },
      acceleration: {
        ax: value(base + 56),
        ay: value(base + 64),
        alpha: value(base + 72)
      }
    };
  });
  if (differential) {
    return {
      sampleType: "Differential",
      samples: samples.map((sample, index) => ({
        ...sample,
        leftVelocity: value(index * structSize + 80),
        rightVelocity: value(index * structSize + 88)
      }))
    };
  }
  return { sampleType: "Holonomic", samples };
}
