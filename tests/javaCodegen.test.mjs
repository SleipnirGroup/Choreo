import assert from "node:assert/strict";
import { test } from "node:test";
import { mkdtemp, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { spawnSync } from "node:child_process";
import { parseDeclarationDocument } from "@choreo/expression-language";
import { generateJavaFiles } from "../src/document/JavaCodegen.ts";
import { newTrajectory } from "../src/document/ProjectDocumentStore.ts";
import { DEFAULT_VARIABLES_SOURCE } from "../src/document/defaultVariables.ts";

const config = {
  root: "../robot/src/main/java/frc/robot/generated",
  language: "Java",
  genVars: true,
  genTrajData: true,
  useChoreoLib: true
};
// Set this to the built `choreo-core` render_v4_java example for native integration tests.
const renderer = process.env.CHOREO_JAVA_RENDERER;
globalThis.window = {
  __TAURI_INTERNALS__: {
    invoke: async (command, args) => {
      assert.equal(command, "render_v4_java");
      const processResult = spawnSync(renderer, [], {
        input: JSON.stringify(args),
        encoding: "utf8",
        timeout: 30000
      });
      assert.equal(processResult.status, 0, processResult.stderr);
      const result = JSON.parse(processResult.stdout);
      if (result.error) throw new Error(result.error);
      return result.result;
    }
  }
};
const signal = new AbortController().signal;
const point = (x, y) => ({ translation: { x, y }, rotation: { radians: 0 } });
const values = {
  "config.radius": { type: "Quantity", value: 0.05, dimension: { meter: 1 } },
  "config.gain": {
    type: "Quantity",
    value: 2,
    dimension: { ampere: -1, kilogram: 1 }
  },
  "config.Units": { type: "Quantity", value: 1 },
  "config.bumper": {
    type: "Polygon",
    value: {
      vertices: [
        { x: 1, y: 2 },
        { x: 3, y: 4 },
        { x: 5, y: 6 }
      ]
    }
  },
  start: { type: "Pose", value: point(1, 2) },
  shift: { type: "Transform", value: point(2, 3) },
  box: {
    type: "Rectangle",
    value: { center: point(0, 0), xWidth: 2, yWidth: 3 }
  },
  ellipse: {
    type: "Ellipse",
    value: { center: point(0, 0), xSemiAxis: 2, ySemiAxis: 3 }
  }
};
const client = {
  analyze: async (name) => {
    if (!values[name]) throw new Error(`Unknown variable ${name}`);
    return { status: "valid", preview: values[name], dependencies: [] };
  }
};
const source = `
namespace config {
  radius: Length = 0.05 m;
  gain: Quantity("kg/A") = 2 kg/A;
  bumper: Polygon = [Translation(1 m, 2 m), Translation(3 m, 4 m), Translation(5 m, 6 m)];
}
start: Pose = Pose(1 m, 2 m, 0 rad);
shift: Transform = Transform(2 m, 3 m, 0 rad);
box: Rectangle = Rectangle(Pose(0 m, 0 m, 0 rad), 2 m, 3 m);
ellipse: Ellipse = Ellipse(Pose(0 m, 0 m, 0 rad), 2 m, 3 m);
`;

function trajectory(name = "First Path") {
  const result = newTrajectory(name);
  const samples = [0, 1, 2].map((time) => ({ time, pose: point(time, 0) }));
  result.output = {
    sampleType: "Holonomic",
    waypoints: [0, 1, 2],
    intervals: [1, 1],
    splits: [0, 1],
    trajectory: { samples }
  };
  return result;
}

test("passes analyzed declarations and trajectory inputs to the native renderer", async () => {
  const original = window.__TAURI_INTERNALS__.invoke;
  const expected = {
    files: { "ChoreoVars.java": "native output" },
    warnings: []
  };
  let received;
  let checks = 0;
  window.__TAURI_INTERNALS__.invoke = async (command, args) => {
    assert.equal(command, "render_v4_java");
    received = args;
    return expected;
  };
  try {
    const paths = [{ document: trajectory(), fresh: true }];
    const result = await generateJavaFiles(
      config,
      source,
      paths,
      client,
      signal,
      () => checks++
    );
    assert.equal(result, expected);
    assert.deepEqual(received.config, config);
    assert.equal(received.paths, paths);
    assert.deepEqual(received.declarations[0], {
      kind: "namespace",
      path: "config"
    });
    assert.deepEqual(received.declarations[1], {
      kind: "variable",
      name: "radius",
      namespace: "config",
      preview: values["config.radius"]
    });
    assert.equal(checks, 8);
  } finally {
    window.__TAURI_INTERNALS__.invoke = original;
  }
});

test("validates settings and variables before calling the native renderer", async () => {
  const original = window.__TAURI_INTERNALS__.invoke;
  let invoked = false;
  window.__TAURI_INTERNALS__.invoke = async () => {
    invoked = true;
    return { files: {}, warnings: [] };
  };
  try {
    await assert.rejects(
      generateJavaFiles(
        config,
        "broken: Length = ;",
        [],
        client,
        signal,
        () => {}
      ),
      /Fix the variables document/
    );
    await assert.rejects(
      generateJavaFiles(
        { ...config, root: "../generated" },
        source,
        [],
        client,
        signal,
        () => {}
      ),
      /valid Java package/
    );
    assert.equal(invoked, false);
    await generateJavaFiles(
      { ...config, genTrajData: false },
      "start = Pose(1 m, 2 m, 0 rad);",
      [],
      client,
      signal,
      () => {}
    );
    assert.equal(invoked, true);
  } finally {
    window.__TAURI_INTERNALS__.invoke = original;
  }
});

test(
  "generates evaluated variables, namespaces and split trajectory metadata",
  { skip: !renderer },
  async () => {
    const result = await generateJavaFiles(
      config,
      source,
      [
        { document: trajectory(), fresh: true },
        { document: newTrajectory("Empty"), fresh: null }
      ],
      client,
      signal,
      () => {}
    );
    assert.match(
      result.files["ChoreoVars.java"],
      /package frc\.robot\.generated;/
    );
    assert.match(result.files["ChoreoVars.java"], /class config/);
    assert.match(
      result.files["ChoreoVars.java"],
      /Distance radius = Units\.Meters\.of\(0\.05\)/
    );
    assert.match(
      result.files["ChoreoVars.java"],
      /List<Translation2d> bumper = List\.of/
    );
    assert.match(result.files["ChoreoTraj.java"], /ChoreoTraj First_Path\$0/);
    assert.match(result.files["ChoreoTraj.java"], /ChoreoTraj First_Path\$1/);
    assert.match(
      result.files["ChoreoTraj.java"],
      /routine\.trajectory\(name, segment\.getAsInt\(\)\)/
    );
    assert.equal(result.warnings.length, 2);
    assert.match(result.warnings[0], /SI double/);
    assert.match(result.warnings[1], /no generated output/);
  }
);

test(
  "generates Java for unannotated variables",
  { skip: !renderer },
  async () => {
    const result = await generateJavaFiles(
      { ...config, genTrajData: false },
      source
        .replace("radius: Length =", "radius =")
        .replace("start: Pose =", "start ="),
      [],
      client,
      signal,
      () => {}
    );
    assert.match(
      result.files["ChoreoVars.java"],
      /Distance radius = Units\.Meters\.of\(0\.05\)/
    );
    assert.match(result.files["ChoreoVars.java"], /Pose2d start =/);
  }
);

test(
  "rejects collisions and invalid variables before producing files",
  { skip: !renderer },
  async () => {
    await assert.rejects(
      generateJavaFiles(
        config,
        source,
        [
          { document: trajectory("First Path"), fresh: true },
          { document: trajectory("First-Path"), fresh: true }
        ],
        client,
        signal,
        () => {}
      ),
      /identifier collision/
    );
    await assert.rejects(
      generateJavaFiles(
        config,
        "broken: Length = ;",
        [],
        client,
        signal,
        () => {}
      ),
      /Fix the variables document/
    );
    await assert.rejects(
      generateJavaFiles(
        { ...config, root: "../generated" },
        source,
        [],
        client,
        signal,
        () => {}
      ),
      /valid Java package/
    );
    await assert.rejects(
      generateJavaFiles(
        config,
        "namespace config { Units: Number = 1; }",
        [],
        client,
        signal,
        () => {}
      ),
      /identifier collision/
    );
    await assert.rejects(
      generateJavaFiles(
        { ...config, genVars: false },
        "",
        [{ document: trajectory("name"), fresh: true }],
        client,
        signal,
        () => {}
      ),
      /identifier collision/
    );
  }
);

async function compileJava(filesToCompile) {
  const directory = await mkdtemp(join(tmpdir(), "choreo-codegen-"));
  try {
    const files = await Promise.all(
      Object.entries(filesToCompile).map(async ([name, text]) => {
        const file = join(directory, name);
        await writeFile(file, text);
        return file;
      })
    );
    const compiled = spawnSync(
      process.env.CHOREO_JAVAC,
      [
        "-classpath",
        process.env.CHOREO_JAVA_CLASSPATH,
        "-d",
        directory,
        ...files
      ],
      { encoding: "utf8" }
    );
    assert.equal(
      compiled.status,
      0,
      compiled.stderr || compiled.error?.message
    );
  } finally {
    await rm(directory, { recursive: true, force: true });
  }
}

test(
  "generated Java compiles against WPILib",
  {
    skip:
      !renderer ||
      !process.env.CHOREO_JAVAC ||
      !process.env.CHOREO_JAVA_CLASSPATH
  },
  async () => {
    const result = await generateJavaFiles(
      config,
      source,
      [
        { document: trajectory(), fresh: true },
        { document: trajectory('Quoted " path'), fresh: false }
      ],
      client,
      signal,
      () => {}
    );
    await compileJava(result.files);
  }
);

test(
  "generates Java from the native expression service and default config",
  {
    skip: !renderer || !process.env.CHOREO_DOCUMENT_SERVER
  },
  async () => {
    const declarations = [];
    function collect(nodes) {
      for (const node of nodes) {
        if (node.kind === "namespace") collect(node.declarations);
        else declarations.push([...node.namespace, node.name].join("."));
      }
    }
    collect(parseDeclarationDocument(DEFAULT_VARIABLES_SOURCE).declarations);
    const request = (id, method, params) => {
      const body = JSON.stringify({ jsonrpc: "2.0", id, method, params });
      return `Content-Length: ${Buffer.byteLength(body)}\r\n\r\n${body}`;
    };
    const input =
      request(1, "initialize", {}) +
      request(2, "expression/setVariableDocument", {
        source: DEFAULT_VARIABLES_SOURCE
      }) +
      request(3, "choreo/evaluateConfig", {}) +
      declarations
        .map((expression, index) =>
          request(index + 4, "expression/analyze", { expression })
        )
        .join("");
    const processResult = spawnSync(process.env.CHOREO_DOCUMENT_SERVER, [], {
      input,
      encoding: "utf8",
      timeout: 30000
    });
    assert.equal(processResult.status, 0, processResult.stderr);
    const bytes = Buffer.from(processResult.stdout);
    const results = new Map();
    for (let offset = 0; offset < bytes.length; ) {
      const end = bytes.indexOf("\r\n\r\n", offset);
      assert.notEqual(end, -1);
      const header = /^Content-Length: (\d+)$/.exec(
        bytes.subarray(offset, end).toString("ascii")
      );
      assert.ok(header);
      const start = end + 4;
      const reply = JSON.parse(
        bytes.subarray(start, start + Number(header[1])).toString()
      );
      results.set(reply.id, reply);
      offset = start + Number(header[1]);
    }
    assert.deepEqual(results.get(2).result.diagnostics, []);
    assert.equal(results.get(3).error, undefined);
    const analyzed = new Map(
      declarations.map((name, index) => {
        const reply = results.get(index + 4);
        assert.equal(reply.error, undefined, name);
        return [name, reply.result];
      })
    );
    const result = await generateJavaFiles(
      { ...config, genTrajData: false },
      DEFAULT_VARIABLES_SOURCE,
      [],
      { analyze: async (name) => analyzed.get(name) },
      signal,
      () => {}
    );
    assert.match(result.files["ChoreoVars.java"], /class config/);
    assert.match(
      result.files["ChoreoVars.java"],
      /List<Translation2d> bumpers/
    );
    assert.match(result.files["ChoreoVars.java"], /class motor/);
    assert.match(result.files["ChoreoVars.java"], /Distance radius/);
    if (process.env.CHOREO_JAVAC && process.env.CHOREO_JAVA_CLASSPATH) {
      await compileJava(result.files);
    }
  }
);
