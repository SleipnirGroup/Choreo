import assert from "node:assert/strict";
import { test } from "node:test";
import { sample } from "../src/util/MathUtil.ts";

function point(time, x, y, radians) {
  return {
    time,
    pose: { translation: { x, y }, rotation: { radians } },
    velocity: { vx: 0, vy: 0, omega: 0 },
    acceleration: { ax: 0, ay: 0, alpha: 0 }
  };
}

test("visualizes v4 sample positions and the shortest rotation", () => {
  const samples = [
    point(0, -2, 1, (170 * Math.PI) / 180),
    point(2, 2, 3, (-170 * Math.PI) / 180)
  ];
  assert.deepEqual(sample(-1, samples), {
    x: -2,
    y: 1,
    rot: (170 * Math.PI) / 180
  });
  const middle = sample(1, samples);
  assert.equal(middle.x, 0);
  assert.equal(middle.y, 2);
  assert.ok(Math.abs(middle.rot - Math.PI) < 1e-12);
  assert.deepEqual(sample(3, samples), {
    x: 2,
    y: 3,
    rot: (-170 * Math.PI) / 180
  });
  assert.equal(sample(0, []), undefined);
});
