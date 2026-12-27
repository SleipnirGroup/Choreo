import assert from "node:assert/strict";
import { test } from "node:test";
import { decodeProgressSamples } from "../src/progress.ts";

function message(driveType, values) {
  const buffer = new ArrayBuffer(values.length * 8);
  const data = new DataView(buffer);
  values.forEach((value, index) => data.setFloat64(index * 8, value, true));
  const binary = String.fromCharCode(...new Uint8Array(buffer));
  return {
    version: 1,
    event: "incompleteTrajectory",
    driveType,
    sampleCount: 1,
    sampleStructType:
      driveType === "Differential"
        ? "struct:DifferentialSample"
        : "struct:HolonomicSample",
    sampleStructSize: buffer.byteLength,
    samplesBase64: btoa(binary)
  };
}

test("decodes WPILib holonomic and differential samples", () => {
  const values = [1, 2, 3, 0.5, 4, 5, 6, 7, 8, 9];
  const expected = {
    time: 1,
    pose: { translation: { x: 2, y: 3 }, rotation: { radians: 0.5 } },
    velocity: { vx: 4, vy: 5, omega: 6 },
    acceleration: { ax: 7, ay: 8, alpha: 9 }
  };
  assert.deepEqual(decodeProgressSamples(message("Swerve", values)), {
    sampleType: "Holonomic",
    samples: [expected]
  });
  assert.deepEqual(
    decodeProgressSamples(message("Differential", [...values, 10, 11])),
    {
      sampleType: "Differential",
      samples: [{ ...expected, leftVelocity: 10, rightVelocity: 11 }]
    }
  );
});

test("rejects malformed or non-finite progress samples", () => {
  const valid = message("Swerve", Array(10).fill(0));
  assert.throws(() => decodeProgressSamples({ ...valid, sampleCount: 2 }));
  assert.throws(() =>
    decodeProgressSamples({
      ...valid,
      samplesBase64: valid.samplesBase64 + "!"
    })
  );
  assert.throws(() =>
    decodeProgressSamples({ ...valid, sampleStructType: "struct:Other" })
  );
  assert.throws(() =>
    decodeProgressSamples(message("Swerve", [NaN, ...Array(9).fill(0)]))
  );
});
