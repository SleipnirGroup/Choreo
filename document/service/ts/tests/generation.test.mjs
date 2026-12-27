import assert from "node:assert/strict";
import { test } from "node:test";
import {
  mergeGeneratedOutput,
  sameGenerationInputs
} from "../src/generation.ts";

function input() {
  const pose = (x) => ({
    exp: `Pose(${x} m, 0 m)`,
    val: { translation: { x, y: 0 }, rotation: { radians: 0 } }
  });
  const waypoint = (uuid, x) => ({
    uuid,
    pose: pose(x),
    intervals: 10,
    split: false,
    fixTranslation: true,
    fixHeading: true,
    overrideIntervals: true
  });
  return {
    config: {
      driveType: "Differential",
      mass: 5,
      inertia: 3,
      gearing: 6,
      radius: 0.05,
      cof: 1,
      differential: { trackwidth: 0.5 },
      bumpers: {
        vertices: [
          { x: 0, y: 0 },
          { x: 1, y: 0 },
          { x: 0, y: 1 }
        ]
      },
      motor: {
        freeSpeed: 10,
        stallTorque: 1,
        kT: 0.02,
        kV: 0.02,
        supplyLimit: 40,
        statorLimit: 60
      }
    },
    trajectory: {
      uuid: "00000000-0000-4000-8000-000000000001",
      name: "Path",
      version: 4,
      config: null,
      snapshot: null,
      output: null,
      params: {
        targetDt: { exp: "20 ms", val: 0.02 },
        waypoints: [
          waypoint("00000000-0000-4000-8000-000000000002", 0),
          waypoint("00000000-0000-4000-8000-000000000003", 1)
        ],
        constraints: [
          {
            uuid: "00000000-0000-4000-8000-000000000004",
            from: "first",
            to: "last",
            enabled: true,
            data: {
              type: "MaxLinearVelocity",
              max: { exp: "1 m/s", val: 1 }
            }
          }
        ]
      },
      events: []
    }
  };
}

function workerOutput(submitted) {
  const generated = structuredClone(submitted.trajectory);
  generated.config = structuredClone(submitted.config);
  generated.snapshot = structuredClone(submitted.trajectory.params);
  generated.output = {
    sampleType: "Differential",
    waypoints: [0, 2],
    intervals: [10],
    splits: [0],
    trajectory: {
      samples: Array.from({ length: 11 }, (_, i) => ({
        time: i / 5,
        pose: {
          translation: { x: i / 10, y: 0 },
          rotation: { radians: 0 }
        },
        velocity: { vx: 0, vy: 0, omega: 0 },
        acceleration: { ax: 0, ay: 0, alpha: 0 },
        leftVelocity: 0,
        rightVelocity: 0
      }))
    }
  };
  return generated;
}

test("ignores expression spelling and inactive inputs", () => {
  const before = input();
  const after = structuredClone(before);
  after.trajectory.name = "Renamed";
  after.trajectory.params.waypoints[0].pose.exp = "Pose(0 cm, 0 cm)";
  after.trajectory.params.waypoints[0].split = true;
  after.trajectory.params.waypoints[1].split = true;
  after.trajectory.params.waypoints[1].intervals = 99;
  after.trajectory.params.targetDt.val = 4;
  after.trajectory.params.constraints[0].from = "last";
  after.trajectory.params.constraints[0].to = "first";
  after.trajectory.params.constraints.push({
    uuid: "00000000-0000-4000-8000-000000000005",
    from: "first",
    enabled: false,
    data: { type: "MaxLinearVelocity", max: { exp: "invalid", val: null } }
  });
  assert.equal(sameGenerationInputs(before, after), true);
});

test("detects effective motion and config changes", () => {
  const before = input();
  const after = structuredClone(before);
  after.trajectory.params.waypoints[0].pose.val.translation.x = 2;
  assert.equal(sameGenerationInputs(before, after), false);
  after.trajectory.params.waypoints[0].pose.val.translation.x = 0;
  after.trajectory.params.constraints[0].data.max.val = 2;
  assert.equal(sameGenerationInputs(before, after), false);
  after.trajectory.params.constraints[0].data.max.val = 1;
  after.config.differential.trackwidth = 0.6;
  assert.equal(sameGenerationInputs(before, after), false);
});

test("compares target time step only for automatic intervals", () => {
  const before = input();
  const after = structuredClone(before);
  before.trajectory.params.waypoints[0].overrideIntervals = false;
  after.trajectory.params.waypoints[0].overrideIntervals = false;
  after.trajectory.params.waypoints[0].intervals = 99;
  assert.equal(sameGenerationInputs(before, after), true);
  after.trajectory.params.targetDt.val = 0.03;
  assert.equal(sameGenerationInputs(before, after), false);
});

test("does not accept missing caches or unresolved constraint scopes", () => {
  const before = input();
  const after = structuredClone(before);
  after.trajectory.params.waypoints[0].pose.val = null;
  assert.equal(sameGenerationInputs(before, after), false);
  after.trajectory.params.waypoints[0].pose.val =
    before.trajectory.params.waypoints[0].pose.val;
  after.trajectory.params.constraints[0].from = { uuid: "missing" };
  assert.equal(sameGenerationInputs(before, after), false);
});

test("treats interior split and manual interval changes as motion changes", () => {
  const before = input();
  before.trajectory.params.waypoints.splice(
    1,
    0,
    structuredClone(before.trajectory.params.waypoints[0])
  );
  before.trajectory.params.waypoints[1].uuid =
    "00000000-0000-4000-8000-000000000006";
  const after = structuredClone(before);
  after.trajectory.params.waypoints[1].split = true;
  assert.equal(sameGenerationInputs(before, after), false);
  after.trajectory.params.waypoints[1].split = false;
  after.trajectory.params.waypoints[1].intervals++;
  assert.equal(sameGenerationInputs(before, after), false);
});

test("merges generated motion while retaining edits and recomputing marker anchors", () => {
  const submitted = input();
  const current = structuredClone(submitted);
  current.trajectory.name = "Renamed";
  current.trajectory.params.waypoints[0].pose.exp = "Pose(0 cm, 0 cm)";
  current.trajectory.events = [
    {
      uuid: "00000000-0000-4000-8000-000000000007",
      name: "New marker",
      enabled: true,
      from: {
        target: "last",
        targetTime: 9,
        offset: { exp: "1 s", val: 1 }
      }
    },
    {
      uuid: "00000000-0000-4000-8000-000000000008",
      name: "Unresolved draft",
      enabled: false,
      from: {
        target: { uuid: "00000000-0000-4000-8000-000000000009" },
        targetTime: 8,
        offset: { exp: "invalid", val: null }
      }
    },
    {
      uuid: "00000000-0000-4000-8000-000000000010",
      name: "First",
      enabled: false,
      from: {
        target: {
          uuid: "00000000-0000-4000-8000-000000000002"
        },
        targetTime: 8,
        offset: { exp: "0 s", val: 0 }
      }
    }
  ];
  const generated = workerOutput(submitted);
  const merged = mergeGeneratedOutput(submitted, current, generated);
  assert.equal(merged.name, "Renamed");
  assert.equal(merged.params.waypoints[0].pose.exp, "Pose(0 cm, 0 cm)");
  assert.equal(merged.events[0].from.targetTime, 2);
  assert.equal(merged.events[0].from.offset.exp, "1 s");
  assert.equal(merged.events[1].from.targetTime, null);
  assert.equal(merged.events[1].from.offset.exp, "invalid");
  assert.equal(merged.events[2].from.targetTime, 0);
  assert.deepEqual(merged.snapshot, submitted.trajectory.params);
  assert.deepEqual(merged.output, generated.output);
  merged.output.waypoints[1] = 3;
  assert.equal(generated.output.waypoints[1], 2);
  assert.equal(current.trajectory.events[0].from.targetTime, 9);
});

test("rejects stale inputs and inconsistent generated output", () => {
  const submitted = input();
  const current = structuredClone(submitted);
  const generated = workerOutput(submitted);
  current.trajectory.params.waypoints[0].pose.val.translation.x = 1;
  assert.equal(mergeGeneratedOutput(submitted, current, generated), null);
  current.trajectory.params.waypoints[0].pose.val.translation.x = 0;
  generated.config.mass++;
  assert.throws(() => mergeGeneratedOutput(submitted, current, generated));
  generated.config.mass--;
  generated.snapshot.waypoints[0].pose.exp = "different";
  assert.throws(() => mergeGeneratedOutput(submitted, current, generated));
  generated.snapshot.waypoints[0].pose.exp =
    submitted.trajectory.params.waypoints[0].pose.exp;
  generated.output.waypoints.pop();
  assert.throws(() => mergeGeneratedOutput(submitted, current, generated));
});
