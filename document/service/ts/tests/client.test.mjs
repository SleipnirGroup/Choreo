import assert from "node:assert/strict";
import { test } from "node:test";
import { DocumentExpressionClient } from "../src/index.ts";

const robot = {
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
};

test("requests evaluated generation from the expression session", async () => {
  const trajectory = {
    version: 4,
    uuid: "id",
    name: "Path",
    config: null,
    snapshot: null,
    output: null,
    params: {
      waypoints: [],
      constraints: [],
      targetDt: { exp: "0.02 s", val: null }
    },
    events: []
  };
  const signal = new AbortController().signal;
  const requests = [];
  const client = new DocumentExpressionClient({
    async requestExtension(method, params, passedSignal) {
      requests.push({ method, params, signal: passedSignal });
      return {
        config: robot,
        trajectory: {
          ...params.trajectory,
          params: {
            ...params.trajectory.params,
            targetDt: { exp: "0.02 s", val: 0.02 }
          }
        }
      };
    }
  });
  assert.deepEqual(await client.evaluateGeneration(trajectory, signal), {
    config: robot,
    trajectory: {
      ...trajectory,
      params: {
        ...trajectory.params,
        targetDt: { exp: "0.02 s", val: 0.02 }
      }
    }
  });
  assert.deepEqual(requests, [
    { method: "choreo/evaluateGeneration", params: { trajectory }, signal }
  ]);
});

test("rejects mismatched trajectory identity and malformed config", async () => {
  const trajectory = {
    version: 4,
    uuid: "id",
    name: "Path",
    config: null,
    snapshot: null,
    output: null,
    params: {
      waypoints: [],
      constraints: [],
      targetDt: { exp: "0.02 s", val: null }
    },
    events: []
  };
  const signal = new AbortController().signal;
  const client = new DocumentExpressionClient({
    async requestExtension(method) {
      return method === "choreo/evaluateConfig"
        ? { ...robot, driveType: "Mecanum" }
        : { config: robot, trajectory: { ...trajectory, uuid: "other" } };
    }
  });
  await assert.rejects(client.evaluateGeneration(trajectory, signal));
  await assert.rejects(client.evaluateConfig(signal));
});

test("rejects changes outside evaluated active inputs", async () => {
  const trajectory = {
    version: 4,
    uuid: "id",
    name: "Path",
    config: null,
    snapshot: null,
    output: null,
    params: {
      waypoints: [],
      constraints: [
        {
          enabled: false,
          data: { type: "MaxLinearVelocity", max: { exp: "draft", val: null } }
        }
      ],
      targetDt: { exp: "0.02 s", val: null }
    },
    events: []
  };
  const client = new DocumentExpressionClient({
    async requestExtension(_method, { trajectory: submitted }) {
      const evaluated = structuredClone(submitted);
      evaluated.params.targetDt.val = 0.02;
      evaluated.params.constraints[0].data.max.val = 1;
      return { config: robot, trajectory: evaluated };
    }
  });
  await assert.rejects(
    client.evaluateGeneration(trajectory, new AbortController().signal),
    /Invalid trajectory/
  );
});

test("captures the submitted trajectory before asynchronous evaluation", async () => {
  const trajectory = {
    version: 4,
    uuid: "id",
    name: "Path",
    config: null,
    snapshot: null,
    output: null,
    params: {
      waypoints: [],
      constraints: [],
      targetDt: { exp: "0.02 s", val: null }
    },
    events: []
  };
  let release;
  const ready = new Promise((resolve) => {
    release = resolve;
  });
  const client = new DocumentExpressionClient({
    async requestExtension(_method, { trajectory: submitted }) {
      await ready;
      submitted.params.targetDt.val = 0.02;
      return { config: robot, trajectory: submitted };
    }
  });
  const pending = client.evaluateGeneration(
    trajectory,
    new AbortController().signal
  );
  trajectory.name = "Changed";
  release();
  const result = await pending;
  assert.equal(result.trajectory.name, "Path");
});

test("rejects malformed evaluated geometry", async () => {
  const trajectory = {
    version: 4,
    uuid: "id",
    name: "Path",
    config: null,
    snapshot: null,
    output: null,
    params: {
      waypoints: [{ pose: { exp: "Pose()", val: null } }],
      constraints: [],
      targetDt: { exp: "0.02 s", val: null }
    },
    events: []
  };
  const client = new DocumentExpressionClient({
    async requestExtension(_method, { trajectory: submitted }) {
      submitted.params.targetDt.val = 0.02;
      submitted.params.waypoints[0].pose.val = {
        translation: { x: 0, y: 0, extra: 1 },
        rotation: { radians: 0 }
      };
      return { config: robot, trajectory: submitted };
    }
  });
  await assert.rejects(
    client.evaluateGeneration(trajectory, new AbortController().signal),
    /Invalid trajectory/
  );
});
