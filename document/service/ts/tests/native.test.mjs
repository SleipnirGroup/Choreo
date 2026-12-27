import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { test } from "node:test";
import { DocumentExpressionClient } from "../src/index.ts";

const source = `
length: Length = 2 m;
namespace config {
  mass: Mass = 5 kg;
  inertia: MoI = 3 kg*m^2;
  gearing: Number = 6;
  radius: Length = 0.05 m;
  cof: Number = 1;
  bumpers: Polygon = [Translation(0 m, 0 m), Translation(1 m, 0 m),
                      Translation(0 m, 1 m)];
  namespace differential { trackwidth: Length = 0.5 m; }
  namespace motor {
    freeSpeed: AngVel = 60 RPM;
    stallTorque: Torque = 1 N*m;
    kT: KT = 0.02 N*m/A;
    k_V: KV = 0.02 V*s/rad;
    supplyLimit: Current = 40 A;
    statorLimit: Current = 60 A;
  }
}`;

test(
  "evaluates a v4 snapshot through the native document server",
  { skip: !process.env.CHOREO_DOCUMENT_SERVER, timeout: 30000 },
  async (t) => {
    const child = spawn(process.env.CHOREO_DOCUMENT_SERVER, [], {
      stdio: ["pipe", "pipe", "inherit"]
    });
    const closed = new Promise((resolve) => child.once("close", resolve));
    t.after(async () => {
      child.stdin.end();
      await closed;
    });
    let bytes = Buffer.alloc(0);
    let id = 0;
    const pending = new Map();
    child.stdout.on("data", (chunk) => {
      bytes = Buffer.concat([bytes, chunk]);
      while (true) {
        const headerEnd = bytes.indexOf("\r\n\r\n");
        if (headerEnd < 0) break;
        const header = bytes.subarray(0, headerEnd).toString("ascii");
        const match = /^Content-Length: (\d+)$/.exec(header);
        assert.ok(match, `invalid frame header: ${header}`);
        const length = Number(match[1]);
        const end = headerEnd + 4 + length;
        if (bytes.length < end) break;
        const response = JSON.parse(bytes.subarray(headerEnd + 4, end));
        bytes = bytes.subarray(end);
        const waiter = pending.get(response.id);
        if (waiter) {
          pending.delete(response.id);
          if (response.error) waiter.reject(new Error(response.error.message));
          else waiter.resolve(response.result);
        }
      }
    });
    child.on("error", (error) => {
      for (const waiter of pending.values()) waiter.reject(error);
      pending.clear();
    });
    function request(method, params) {
      const requestId = ++id;
      const body = Buffer.from(
        JSON.stringify({ jsonrpc: "2.0", id: requestId, method, params })
      );
      return new Promise((resolve, reject) => {
        pending.set(requestId, { resolve, reject });
        child.stdin.write(`Content-Length: ${body.length}\r\n\r\n`);
        child.stdin.write(body);
      });
    }

    await request("initialize", {});
    const publication = await request("expression/setVariableDocument", {
      source
    });
    assert.deepEqual(publication.diagnostics, []);
    const client = new DocumentExpressionClient({ requestExtension: request });
    const trajectory = {
      uuid: "00000000-0000-4000-8000-000000000002",
      name: "Path",
      version: 4,
      config: null,
      snapshot: null,
      output: null,
      params: {
        targetDt: { exp: "0.02 s", val: null },
        waypoints: [
          {
            uuid: "00000000-0000-4000-8000-000000000003",
            pose: { exp: "Pose(length, 0 m)", val: null },
            intervals: 4,
            split: false,
            fixTranslation: true,
            fixHeading: true,
            overrideIntervals: true
          }
        ],
        constraints: [
          {
            uuid: "00000000-0000-4000-8000-000000000004",
            from: "first",
            enabled: true,
            data: {
              type: "PointAt",
              target: { exp: "Translation(1 m, 2 m)", val: null },
              heading: { exp: "Rotation(90 deg)", val: null },
              tolerance: { exp: "5 deg", val: null }
            }
          },
          {
            uuid: "00000000-0000-4000-8000-000000000005",
            from: "first",
            enabled: false,
            data: {
              type: "MaxLinearVelocity",
              max: { exp: "invalid", val: null }
            }
          }
        ]
      },
      events: [
        {
          uuid: "00000000-0000-4000-8000-000000000006",
          name: "Event",
          enabled: true,
          from: {
            target: "first",
            targetTime: null,
            offset: { exp: "0.5 s", val: null }
          }
        }
      ]
    };
    const evaluated = await client.evaluateGeneration(
      trajectory,
      new AbortController().signal
    );
    assert.equal(evaluated.config.driveType, "Differential");
    assert.equal(evaluated.trajectory.params.targetDt.val, 0.02);
    assert.equal(
      evaluated.trajectory.params.waypoints[0].pose.val.translation.x,
      2
    );
    const pointAt = evaluated.trajectory.params.constraints[0].data;
    assert.deepEqual(pointAt.target.val, { x: 1, y: 2 });
    assert.equal(pointAt.heading.val.radians, Math.PI / 2);
    assert.equal(
      evaluated.trajectory.params.constraints[1].data.max.exp,
      "invalid"
    );
    assert.equal(evaluated.trajectory.events[0].from.offset.val, 0.5);

    trajectory.events[0].from.offset.exp = "invalid";
    await assert.rejects(
      client.evaluateGeneration(trajectory, new AbortController().signal)
    );
    const motion = await client.evaluateMotion(
      trajectory,
      new AbortController().signal
    );
    assert.equal(
      motion.trajectory.params.waypoints[0].pose.val.translation.x,
      2
    );
    assert.equal(motion.trajectory.events[0].from.offset.exp, "invalid");
    assert.equal(motion.trajectory.events[0].from.offset.val, null);
  }
);
