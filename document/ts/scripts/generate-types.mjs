import { readFile, writeFile } from "node:fs/promises";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { compileFromFile } from "json-schema-to-typescript";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "../..");
const output = resolve(root, "ts/src/generated.ts");
const args = process.argv.slice(2);
if (args.length > 1 || (args.length === 1 && args[0] !== "--check")) {
  throw new Error("Usage: node scripts/generate-types.mjs [--check]");
}

for (const [schemaName, definition, fileName, constant] of [
  [
    "project.schema.json",
    "ProjectFile",
    "ProjectSchemaVersion.ts",
    "PROJECT_SCHEMA_VERSION"
  ],
  [
    "trajectory.schema.json",
    "TrajectoryFile",
    "TrajSchemaVersion.ts",
    "TRAJ_SCHEMA_VERSION"
  ]
]) {
  const schema = JSON.parse(await readFile(resolve(root, schemaName), "utf8"));
  const version = schema.$defs[definition].properties.version.const;
  const source = await readFile(resolve(root, "ts/src", fileName), "utf8");
  const match = new RegExp(`\\b${constant}\\s*=\\s*(\\d+)\\s*;`).exec(source);
  if (
    !Number.isSafeInteger(version) ||
    !match ||
    Number(match[1]) !== version
  ) {
    throw new Error(
      `${fileName} must match ${definition}'s schema version (${version})`
    );
  }
}

const generated = await compileFromFile(resolve(root, "schema.json"), {
  bannerComment:
    "/* Generated from document JSON schemas. Do not edit by hand. */",
  additionalProperties: false,
  unreachableDefinitions: true,
  ignoreMinAndMaxItems: true,
  style: { printWidth: 80, trailingComma: "none", endOfLine: "lf" }
});

if (args[0] === "--check") {
  const existing = await readFile(output, "utf8");
  if (existing !== generated) {
    throw new Error(
      "Generated document types are stale. Run pnpm --filter @choreo/document generate."
    );
  }
  console.log("Generated document types are up to date.");
} else {
  await writeFile(output, generated);
  console.log("Generated document/ts/src/generated.ts");
}
