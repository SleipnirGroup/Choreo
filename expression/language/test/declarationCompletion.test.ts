import assert from "node:assert/strict";
import test from "node:test";
import {
  completeDeclarationDocument,
  type ExpressionCatalog
} from "../src/index.ts";

const catalog: ExpressionCatalog = {
  variables: {
    pi: { name: "Quantity", dimension: {} },
    "field.width": { name: "Quantity", dimension: { second: 1 } },
    "field.origin": { name: "Pose" },
    "field.pi": { name: "Pose" }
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
  assert.ok(complete("Len|").items.some((item) => item.label === "Length"));
  assert.ok(
    complete("Quantity<met|> speed = 1;").items.some(
      (item) => item.label === "meter"
    )
  );
  assert.deepEqual(complete("Length wid| = 1 m;").items, []);
  assert.deepEqual(complete("// Len|").items, []);
  assert.deepEqual(complete("/* Len| */").items, []);
  assert.deepEqual(complete('Length x = "Po|";').items, []);
});

test("completes scoped variables and preserves absolute edit ranges", () => {
  const source = "// 😀\nnamespace field { Length x = wid|; }";
  const result = complete(source);
  const item = result.items.find((candidate) => candidate.label === "width");
  assert.ok(item);
  assert.equal(item.detail.includes("second"), true);
  assert.equal(item.edit.start, source.indexOf("wid|"));
  assert.equal(item.edit.end, item.edit.start + 3);
  assert.equal(item.edit.cursor, item.edit.start + "width".length);
  assert.ok(
    complete("namespace field { Pose x = ori|; }").items.some(
      (candidate) => candidate.label === "origin"
    )
  );
  assert.ok(
    complete("namespace field { Pose x = field.p|; }").items.some(
      (candidate) => candidate.label === "field.pi"
    )
  );
  assert.ok(
    complete("namespace field { Pose x = p|; }").items.every(
      (candidate) => candidate.label !== "field.pi"
    )
  );
});

test("completes constructor snippets in an unfinished initializer", () => {
  const source = "namespace field {\n  Pose target = Po|";
  const result = complete(source);
  const item = result.items.find((candidate) =>
    candidate.label.startsWith("Pose(")
  );
  assert.ok(item);
  assert.equal(item.edit.start, source.indexOf("Po|"));
  assert.ok(item.edit.tabstops?.length);
});
