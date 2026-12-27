import assert from "node:assert/strict";
import { test } from "node:test";
import { GenerationController } from "../src/document/GenerationController.ts";
import { newProject, newTrajectory } from "../src/document/DocumentFiles.ts";
import { createDocument } from "./retainedDocumentTest.mjs";

function fixture() {
  const project = newProject("Project");
  const path = newTrajectory("Path");
  path.params.waypoints = [0, 1].map((x) => ({
    uuid: crypto.randomUUID(),
    pose: {
      exp: `Pose(${x} m, 0 m, 0 rad)`,
      val: { translation: { x, y: 0 }, rotation: { radians: 0 } }
    },
    intervals: 1,
    overrideIntervals: true,
    fixTranslation: true,
    fixHeading: true,
    split: false
  }));
  const document = createDocument({
    project,
    variablesSource: "valid",
    trajectories: [{ fileName: "Path.traj", document: path }]
  });
  const config = {
    driveType: "Differential",
    mass: 1,
    inertia: 1,
    gearing: 1,
    radius: 1,
    cof: 1,
    differential: { trackwidth: 1 },
    bumpers: {
      vertices: [
        { x: 0, y: 0 },
        { x: 1, y: 0 },
        { x: 0, y: 1 }
      ]
    },
    motor: {
      freeSpeed: 1,
      stallTorque: 1,
      kT: 1,
      kV: 1,
      supplyLimit: 1,
      statorLimit: 1
    }
  };
  let ready;
  let resolveWorker;
  let rejectWorker;
  let submitted;
  const cancelled = [];
  let unlistened = false;
  const expressions = {
    evaluateGeneration: async (trajectory) => ({ config, trajectory }),
    evaluateMotion: async (trajectory) => ({ config, trajectory })
  };
  const generator = {
    listen: async (_handle, onReady) => {
      ready = onReady;
      return () => {
        unlistened = true;
      };
    },
    generate: (evaluatedProject, trajectory, handle) => {
      submitted = { evaluatedProject, trajectory, handle };
      return new Promise((resolve, reject) => {
        resolveWorker = resolve;
        rejectWorker = reject;
      });
    },
    cancel: async (handle) => {
      cancelled.push(handle);
    }
  };
  const controller = new GenerationController(
    document,
    expressions,
    generator,
    () => true
  );
  const generated = () => ({
    ...structuredClone(submitted.trajectory),
    config,
    snapshot: structuredClone(submitted.trajectory.params),
    output: {
      sampleType: "Differential",
      intervals: [1],
      waypoints: [0, 1],
      splits: [0],
      trajectory: { samples: [] }
    }
  });
  return {
    path,
    document,
    controller,
    expressions,
    cancelled,
    ready: () => ready(),
    submitted: () => submitted,
    finish: () => resolveWorker(generated()),
    fail: (error) => rejectWorker(error),
    unlistened: () => unlistened
  };
}

async function waitFor(condition) {
  const deadline = Date.now() + 2000;
  while (!condition()) {
    if (Date.now() > deadline) throw new Error("Timed out");
    await new Promise((resolve) => setTimeout(resolve, 0));
  }
}

test("merges generated output while preserving unrelated edits and retiming markers", async () => {
  const f = fixture();
  const pending = f.controller.generate(f.path.uuid, () => {});
  await waitFor(() => f.submitted());
  const path = f.document.pathlist.paths.get(f.path.uuid);
  path.setName("Renamed");
  path.addEventMarker({
    uuid: crypto.randomUUID(),
    name: "Marker",
    enabled: false,
    from: {
      target: "last",
      targetTime: null,
      offset: { exp: "bad(", val: null }
    }
  });
  f.finish();
  await pending;
  const result = f.document.trajectories.get(f.path.uuid).document;
  assert.equal(result.name, "Renamed");
  assert.equal(result.events[0].from.targetTime, 1);
  assert.deepEqual(result.events[0].from.offset, { exp: "bad(", val: null });
  assert.equal(result.output.sampleType, "Differential");
  assert.equal(f.unlistened(), true);
});

test("holds cancellation until the worker is registered", async () => {
  const f = fixture();
  const pending = f.controller.generate(f.path.uuid, () => {});
  await waitFor(() => f.submitted());
  const cancellation = f.controller.cancel(f.path.uuid);
  await Promise.resolve();
  assert.deepEqual(f.cancelled, []);
  f.ready();
  await cancellation;
  assert.deepEqual(f.cancelled, [f.submitted().handle]);
  f.fail(new Error("Trajectory generation cancelled"));
  await assert.rejects(pending, /cancelled/);
  assert.equal(f.unlistened(), true);
});

test("deleting a generated trajectory cancels its pending freshness check", async () => {
  const f = fixture();
  const pending = f.controller.generate(f.path.uuid, () => {});
  await waitFor(() => f.submitted());
  f.finish();
  await pending;
  f.document.pathlist.deletePath(f.path.uuid);
  await new Promise((resolve) => setTimeout(resolve, 100));
});

test("cancels work while expression evaluation is pending", async () => {
  const f = fixture();
  let release;
  f.expressions.evaluateGeneration = (trajectory) =>
    new Promise((resolve) => {
      release = () => resolve({ config: {}, trajectory });
    });
  const pending = f.controller.generate(f.path.uuid, () => {});
  await waitFor(() => release);
  await f.controller.cancelAll();
  release();
  await assert.rejects(pending, /cancelled/);
  assert.equal(f.submitted(), undefined);
});

test("rejects output if the document changes during freshness evaluation", async () => {
  const f = fixture();
  let resolveEvaluation;
  f.expressions.evaluateMotion = (trajectory) =>
    new Promise((resolve) => {
      resolveEvaluation = () =>
        resolve({ config: f.submitted().evaluatedProject.config, trajectory });
    });
  const pending = f.controller.generate(f.path.uuid, () => {});
  await waitFor(() => f.submitted());
  f.finish();
  await waitFor(() => resolveEvaluation);
  f.document.pathlist.paths.get(f.path.uuid).setName("Edit while checking");
  resolveEvaluation();
  await assert.rejects(pending, /changed while checking/);
  assert.equal(f.document.trajectories.get(f.path.uuid).document.output, null);
});

test("accepts output when another trajectory changes during freshness evaluation", async () => {
  const f = fixture();
  const other = newTrajectory("Other");
  f.document.pathlist.addFile("Other.traj", other);
  let resolveEvaluation;
  f.expressions.evaluateMotion = (trajectory) =>
    new Promise((resolve) => {
      resolveEvaluation = () =>
        resolve({ config: f.submitted().evaluatedProject.config, trajectory });
    });
  const pending = f.controller.generate(f.path.uuid, () => {});
  await waitFor(() => f.submitted());
  f.finish();
  await waitFor(() => resolveEvaluation);
  f.document.pathlist.paths.get(other.uuid).setName("Other edited");
  resolveEvaluation();
  await pending;
  assert.equal(
    f.document.trajectories.get(f.path.uuid).document.output.sampleType,
    "Differential"
  );
});

test("cancels freshness evaluation without cancelling a completed worker", async () => {
  const f = fixture();
  let release;
  f.expressions.evaluateMotion = (trajectory) =>
    new Promise((resolve) => {
      release = () =>
        resolve({ config: f.submitted().evaluatedProject.config, trajectory });
    });
  const pending = f.controller.generate(f.path.uuid, () => {});
  await waitFor(() => f.submitted());
  f.ready();
  f.finish();
  await waitFor(() => release);
  await f.controller.cancel(f.path.uuid);
  release();
  await assert.rejects(pending, /cancelled/);
  assert.deepEqual(f.cancelled, []);
  assert.equal(f.document.trajectories.get(f.path.uuid).document.output, null);
});

test("rejects output after a variables context change", async () => {
  const f = fixture();
  const pending = f.controller.generate(f.path.uuid, () => {});
  await waitFor(() => f.submitted());
  f.document.setVariablesSource("changed");
  f.finish();
  await assert.rejects(pending, /context changed/);
  assert.equal(f.document.trajectories.get(f.path.uuid).document.output, null);
});

test("rejects generated output when effective motion inputs change", async () => {
  const f = fixture();
  const pending = f.controller.generate(f.path.uuid, () => {});
  await waitFor(() => f.submitted());
  f.document.pathlist.paths.get(f.path.uuid).params.waypoints[1].pose.setValue({
    translation: { x: 2, y: 0 },
    rotation: { radians: 0 }
  });
  f.finish();
  await assert.rejects(pending, /inputs changed/);
  assert.equal(f.document.trajectories.get(f.path.uuid).document.output, null);
});
