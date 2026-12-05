import { execFile } from "node:child_process";
import { promisify } from "node:util";
import { strict as assert } from "node:assert";
import { test } from "node:test";
import { join } from "node:path";

const exec = promisify(execFile);
const script = join(import.meta.dirname, "..", "geometry-demo.mjs");

test("reports a missing native server before starting the demo", async () => {
  const missing = join(import.meta.dirname, "nonexistent-expression-server");
  await assert.rejects(
    exec(process.execPath, [script, "--server", missing]),
    (error) => {
      assert.match(error.stderr, /Expression server executable not found/);
      assert.match(error.stderr, /nonexistent-expression-server/);
      return true;
    }
  );
});

test("reports invalid launcher arguments", async () => {
  await assert.rejects(
    exec(process.execPath, [script, "--unknown"]),
    (error) => {
      assert.match(error.stderr, /Usage: pnpm demo:geometry/);
      return true;
    }
  );
});
