import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import {
  mkdtempSync,
  readFileSync,
  rmSync,
  rmdirSync,
  writeFileSync
} from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { mergeGeneratedOutput } from "../document/service/ts/src/generation.ts";
import { DEFAULT_VARIABLES_SOURCE } from "../src/document/defaultVariables.ts";

function materializeDefaultConfig(source = DEFAULT_VARIABLES_SOURCE) {
  const request = (id, method, params) => {
    const body = JSON.stringify({ jsonrpc: "2.0", id, method, params });
    return `Content-Length: ${Buffer.byteLength(body)}\r\n\r\n${body}`;
  };
  const result = spawnSync(process.env.CHOREO_DOCUMENT_SERVER, [], {
    input:
      request(1, "initialize", {}) +
      request(2, "expression/setVariableDocument", {
        source
      }) +
      request(3, "choreo/evaluateConfig", {}),
    encoding: "utf8",
    timeout: 30000
  });
  assert.equal(result.status, 0, result.stderr);
  const bytes = Buffer.from(result.stdout);
  const replies = new Map();
  let offset = 0;
  while (offset < bytes.length) {
    const end = bytes.indexOf("\r\n\r\n", offset);
    assert.notEqual(end, -1, "incomplete response header");
    const header = bytes.subarray(offset, end).toString("ascii");
    const match = /^Content-Length: (\d+)$/.exec(header);
    assert.ok(match, `invalid response header: ${header}`);
    const length = Number(match[1]);
    const start = end + 4;
    assert.ok(start + length <= bytes.length, "incomplete response body");
    const reply = JSON.parse(bytes.subarray(start, start + length).toString());
    replies.set(reply.id, reply);
    offset = start + length;
  }
  assert.deepEqual(replies.get(2).result.diagnostics, []);
  assert.equal(replies.get(3).error, undefined);
  return replies.get(3).result;
}

test(
  "new-project variables materialize a valid robot config",
  { skip: !process.env.CHOREO_DOCUMENT_SERVER },
  () => {
    const config = materializeDefaultConfig();
    assert.equal(config.driveType, "Swerve");
    assert.ok(Math.abs(config.mass - 68.0388555) < 1e-6);
    assert.ok(Math.abs(config.radius - 0.0508) < 1e-9);
    assert.equal(config.inertia, 6);
    assert.equal(config.gearing, 6.75);
    assert.equal(config.cof, 1.5);
    assert.ok(Math.abs(config.motor.freeSpeed - 200 * Math.PI) < 1e-9);
    assert.equal(config.motor.stallTorque, 7.09);
    assert.ok(Math.abs(config.motor.kT - 7.09 / 366) < 1e-12);
    assert.ok(Math.abs(config.motor.kV - 12 / (200 * Math.PI)) < 1e-12);
    assert.equal(config.motor.supplyLimit, 80);
    assert.equal(config.motor.statorLimit, 60);
    const inch = 0.0254;
    const corners = (half) =>
      [
        [1, 1],
        [1, -1],
        [-1, -1],
        [-1, 1]
      ].map(([x, y]) => ({
        x: x * half * inch,
        y: y * half * inch
      }));
    for (const [actual, expected] of [
      [config.swerve.positions.vertices, corners(11.375)],
      [config.bumpers.vertices, corners(17.25)]
    ]) {
      assert.equal(actual.length, expected.length);
      actual.forEach((point, index) => {
        assert.ok(Math.abs(point.x - expected[index].x) < 1e-12);
        assert.ok(Math.abs(point.y - expected[index].y) < 1e-12);
      });
    }
  }
);

test(
  "unannotated project configuration materializes the same robot",
  { skip: !process.env.CHOREO_DOCUMENT_SERVER },
  () => {
    const inferred = DEFAULT_VARIABLES_SOURCE.replace(/: \w+(?= =)/g, "");
    assert.deepEqual(
      materializeDefaultConfig(inferred),
      materializeDefaultConfig()
    );
  }
);

test(
  "new-project config generates a trajectory with the reviewed worker",
  {
    skip:
      !process.env.CHOREO_DOCUMENT_SERVER ||
      !process.env.CHOREO_GENERATOR ||
      !process.env.CHOREO_GENERATOR_FIXTURE,
    timeout: 120000
  },
  () => {
    const directory = mkdtempSync(join(tmpdir(), "choreo-default-config-"));
    const projectPath = join(directory, "schema-project.json");
    const trajectoryPath = join(directory, "schema-trajectory.json");
    const outputPath = join(directory, "output.traj");
    try {
      const fixture = spawnSync(
        process.env.CHOREO_GENERATOR_FIXTURE,
        [directory],
        {
          encoding: "utf8"
        }
      );
      assert.equal(fixture.status, 0, fixture.stderr);
      const project = JSON.parse(readFileSync(projectPath, "utf8"));
      const trajectory = JSON.parse(readFileSync(trajectoryPath, "utf8"));
      project.config = materializeDefaultConfig();
      trajectory.params.constraints = [];
      trajectory.events = [];
      trajectory.params.waypoints[0].intervals = 10;
      trajectory.params.waypoints[0].overrideIntervals = true;
      trajectory.params.waypoints[1].pose.exp = "Pose(1 m, 0 m)";
      trajectory.params.waypoints[1].pose.val.translation.x = 1;
      writeFileSync(projectPath, JSON.stringify(project));
      writeFileSync(trajectoryPath, JSON.stringify(trajectory));
      const worker = spawnSync(
        process.env.CHOREO_GENERATOR,
        [
          "--chor",
          projectPath,
          "--trajectory",
          trajectoryPath,
          "--output",
          outputPath
        ],
        { encoding: "utf8", timeout: 120000 }
      );
      assert.equal(worker.status, 0, worker.stderr);
      const output = JSON.parse(readFileSync(outputPath, "utf8"));
      assert.deepEqual(output.config, project.config);
      assert.deepEqual(output.output.intervals, [10]);
      assert.equal(output.output.trajectory.samples.length, 11);
      const current = structuredClone(trajectory);
      current.name = "Renamed during generation";
      current.events.push({
        uuid: "00000000-0000-4000-8000-000000000099",
        name: "Disabled draft",
        enabled: false,
        from: {
          target: "last",
          targetTime: 9,
          offset: { exp: "incomplete(", val: null }
        }
      });
      const merged = mergeGeneratedOutput(
        { config: project.config, trajectory },
        { config: project.config, trajectory: current },
        output
      );
      assert.equal(merged.name, "Renamed during generation");
      assert.equal(merged.events[0].from.offset.exp, "incomplete(");
      assert.equal(
        merged.events[0].from.targetTime,
        output.output.waypoints[1]
      );
    } finally {
      for (const file of [projectPath, trajectoryPath, outputPath]) {
        rmSync(file, { force: true });
      }
      rmdirSync(directory);
    }
  }
);
