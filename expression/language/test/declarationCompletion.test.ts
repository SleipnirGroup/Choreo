import assert from "node:assert/strict";
import test from "node:test";
import {
  completeDeclarationDocument,
  declarationTypeInlayHints,
  type ExpressionCatalog
} from "../src/index.ts";

const catalog: ExpressionCatalog = {
  variables: {
    pi: { name: "Quantity", dimension: {} },
    "field.width": { name: "Quantity", dimension: { second: 1 } },
    "field.origin": { name: "Pose" }
  },
  units: {
    m: { name: "Quantity", dimension: { meter: 1 } },
    meter: { name: "Quantity", dimension: { meter: 1 } },
    s: { name: "Quantity", dimension: { second: 1 } }
  },
  types: { Length: { name: "Quantity", dimension: { meter: 1 } } },
  functions: [
    {
      name: "Pose",
      returnType: "Pose",
      parameterTypes: ["Length", "Length"],
      parameterNames: ["x", "y"],
      variadic: false,
      isMethod: false
    }
  ]
};

function complete(source: string, marker = "|") {
  const cursor = source.indexOf(marker);
  assert.notEqual(cursor, -1);
  return completeDeclarationDocument(
    { source: source.replace(marker, ""), cursor, manual: true },
    catalog
  );
}

test("completes types and quantity units, but not names or comments", () => {
  assert.ok(
    complete("width: Len|").items.some((item) => item.label === "Length")
  );
  assert.ok(
    complete("names|").items.some((item) => item.label === "namespace")
  );
  assert.ok(
    complete('speed: Quantity("met|") = 1;').items.some(
      (item) => item.label === "meter"
    )
  );
  assert.deepEqual(complete("wid|: Length = 1 m;").items, []);
  assert.deepEqual(complete("// Len|").items, []);
  assert.deepEqual(complete("/* Len| */").items, []);
  assert.deepEqual(complete('x: Length = "Po|";').items, []);
  const unit = complete('speed: Quantity("met|/s") = 1;').items.find(
    (item) => item.label === "meter"
  );
  assert.ok(unit);
  assert.equal(unit.edit.start, 'speed: Quantity("'.length);
  assert.equal(unit.edit.end, unit.edit.start + 3);
});

test("completes fully qualified variables and preserves absolute edit ranges", () => {
  const source = "// 😀\nnamespace field { x: Length = field.wid|; }";
  const result = complete(source);
  const item = result.items.find(
    (candidate) => candidate.label === "field.width"
  );
  assert.ok(item);
  assert.equal(item.detail.includes("second"), true);
  assert.equal(item.edit.start, source.indexOf("field.wid|"));
  assert.equal(item.edit.end, item.edit.start + "field.wid".length);
  assert.equal(item.edit.cursor, item.edit.start + "field.width".length);
  assert.ok(
    complete("namespace field { x: Pose = field.ori|; }").items.some(
      (candidate) => candidate.label === "field.origin"
    )
  );
  assert.ok(
    complete("namespace field { x: Pose = ori|; }").items.every(
      (candidate) => candidate.label !== "origin"
    )
  );
});

test("completes constructor snippets in an unfinished initializer", () => {
  const source = "namespace field {\n  target: Pose = Po|";
  const result = complete(source);
  const item = result.items.find((candidate) =>
    candidate.label.startsWith("Pose(")
  );
  assert.ok(item);
  assert.equal(item.edit.start, source.indexOf("Po|"));
  assert.ok(item.edit.tabstops?.length);
});

test("does not suggest self or later document declarations", () => {
  const source =
    "namespace field { target: Pose = field.ori|; origin: Pose = Pose(); }";
  assert.ok(
    complete(source).items.every(
      (candidate) => candidate.label !== "field.origin"
    )
  );
  const earlier =
    "namespace field { origin: Pose = Pose(); target: Pose = field.ori|; }";
  assert.ok(
    complete(earlier).items.some(
      (candidate) => candidate.label === "field.origin"
    )
  );
  assert.ok(
    complete("namespace field { origin: Pose = field.ori|; }").items.every(
      (candidate) => candidate.label !== "field.origin"
    )
  );
  const shadowed =
    "width: Length = 1 m; namespace field { target: Length = wid|; width: Length = 2 m; }";
  const cursor = shadowed.indexOf("|");
  const result = completeDeclarationDocument(
    { source: shadowed.replace("|", ""), cursor, manual: true },
    {
      ...catalog,
      variables: {
        width: { name: "Quantity", dimension: { meter: 1 } },
        "field.width": { name: "Quantity", dimension: { meter: 1 } }
      }
    }
  );
  assert.ok(result.items.some((candidate) => candidate.label === "width"));
  assert.ok(
    result.items.every((candidate) => candidate.label !== "field.width")
  );
});

test("completes earlier draft declarations that have not been published", () => {
  const source =
    "namespace robot { track: Length = 2 m; result: Length = robot.tra|; }";
  assert.ok(
    complete(source).items.some(
      (candidate) => candidate.label === "robot.track"
    )
  );
  assert.ok(
    complete(
      "namespace robot { track: Length = ; result: Length = robot.tra|; }"
    ).items.every((candidate) => candidate.label !== "robot.track")
  );
});

test("infers earlier unannotated declarations for completion", () => {
  const source = "namespace robot { track = 2 m; result = robot.tra|; }";
  assert.ok(
    complete(source).items.some(
      (candidate) => candidate.label === "robot.track"
    )
  );
  assert.ok(
    complete(
      "namespace robot { result = robot.tra|; track = 2 m; }"
    ).items.every((candidate) => candidate.label !== "robot.track")
  );
});

test("shows inferred dimensions and geometry without modifying annotations", () => {
  const source =
    "// 😀\nnamespace field { width = 2 s; origin = Pose(0 m, 0 m); typed: Length = 1 m; }";
  const hints = declarationTypeInlayHints(source, catalog);
  assert.deepEqual(hints, [
    { position: source.indexOf("width") + "width".length, label: "Time" },
    { position: source.indexOf("origin") + "origin".length, label: "Pose" }
  ]);
});

test("completes the following declaration after a missing semicolon", () => {
  const source = "width: Length = 1 m\nresult: Pose = Po|";
  assert.ok(
    complete(source).items.some((candidate) =>
      candidate.label.startsWith("Pose(")
    )
  );
});

test("suggests a declaration snippet for an unknown name at a boundary", () => {
  const source = "// 😀\nwidth: Length = 1 m;\nheig|ht";
  const item = complete(source).items.find(
    (candidate) => candidate.kind === "Snippet"
  );
  assert.ok(item);
  assert.equal(item.edit.text, "height: Number = 0;");
  assert.equal(item.edit.start, source.indexOf("heig|"));
  assert.equal(item.edit.end, item.edit.start + "height".length);
  assert.deepEqual(
    item.edit.tabstops?.map(({ start, end }) =>
      item.edit.text.slice(start, end)
    ),
    ["Number", "0"]
  );
  assert.equal(item.edit.cursor, item.edit.start + item.edit.text.length);

  assert.ok(
    complete("width: Length = 1 m\nheig|").items.some(
      (candidate) => candidate.kind === "Snippet"
    )
  );
});

test("does not offer declaration snippets inside expressions or for known names", () => {
  for (const source of [
    "width: Length = hei|",
    "width: Length = 1 m +\nhei|",
    "width: Length = 1 m;\nm|",
    "width: Length = 1 m;\npi|",
    "width: Length = 1 m;\nPose|",
    "width: Length = 1 m;\nhei|: Length = 2 m;",
    "// hei|",
    'width: Length = "hei|";'
  ]) {
    assert.ok(
      complete(source).items.every((candidate) => candidate.kind !== "Snippet"),
      source
    );
  }
});
