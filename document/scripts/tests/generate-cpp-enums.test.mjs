import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import {
  copyFile,
  mkdir,
  mkdtemp,
  readFile,
  rm,
  writeFile
} from "node:fs/promises";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";

const source = resolve(dirname(fileURLToPath(import.meta.url)), "../..");

test("C++ enum generation follows the schema and rejects stale output", async () => {
  const root = await mkdtemp(join(tmpdir(), "choreo-enum-test-"));
  try {
    await mkdir(join(root, "scripts"));
    await mkdir(join(root, "cpp/include/choreo/document"), { recursive: true });
    await copyFile(
      join(source, "scripts/generate-cpp-enums.mjs"),
      join(root, "scripts/generate-cpp-enums.mjs")
    );
    const schemaPath = join(root, "project.schema.json");
    await copyFile(join(source, "project.schema.json"), schemaPath);
    const run = (...args) =>
      spawnSync(
        process.execPath,
        [join(root, "scripts/generate-cpp-enums.mjs"), ...args],
        {
          encoding: "utf8"
        }
      );

    assert.equal(run().status, 0);
    assert.equal(run("--check").status, 0);
    const schema = JSON.parse(await readFile(schemaPath, "utf8"));
    const language = schema.$defs.CodeGenConfig.properties.language;
    language.enum.push("Rust");
    language["x-choreo-cpp-enum-names"].push("Rust");
    await writeFile(schemaPath, JSON.stringify(schema));
    const stale = run("--check");
    assert.notEqual(stale.status, 0);
    assert.match(stale.stderr, /Generated C\+\+ enums are stale/);
    assert.equal(run().status, 0);
    const output = await readFile(
      join(root, "cpp/include/choreo/document/codegen_language.hpp"),
      "utf8"
    );
    assert.match(output, /\/\/ Copyright \(c\) Choreo contributors/);
    assert.match(output, /case CodeGenLanguage::Rust:\s+return "Rust";/);
    assert.match(
      output,
      /if \(value == "Rust"\)\s*\{\s*return CodeGenLanguage::Rust;/
    );
    assert.equal(run("--check").status, 0);

    language["x-choreo-cpp-enum-names"].pop();
    await writeFile(schemaPath, JSON.stringify(schema));
    const invalid = run();
    assert.notEqual(invalid.status, 0);
    assert.match(
      invalid.stderr,
      /Invalid C\+\+ code generation language enum schema/
    );
  } finally {
    await rm(root, { recursive: true, force: true });
  }
});
