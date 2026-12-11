import assert from "node:assert/strict";
import test from "node:test";
import { ExpressionSyntaxError, parseExpression } from "../src/parser.ts";
import type { Expression } from "../src/parser.ts";

const isUnit = (name: string) => name === "m" || name === "minute";

function evaluate(node: Expression, values: Record<string, number>): number {
  switch (node.kind) {
    case "number":
      return Number(node.text);
    case "identifier": {
      const value = values[node.text];
      assert.notEqual(value, undefined, `Unknown identifier ${node.text}`);
      return value;
    }
    case "group":
      return evaluate(node.expression, values);
    case "unary": {
      const value = evaluate(node.operand, values);
      if (node.operator === "-") return -value;
      if (node.operator === "+") return value;
      throw new Error(`Unsupported unary operator ${node.operator}`);
    }
    case "binary":
    case "implicit": {
      const left = evaluate(node.left, values);
      const right = evaluate(node.right, values);
      switch (node.operator) {
        case "+":
          return left + right;
        case "-":
          return left - right;
        case "*":
          return left * right;
        case "/":
          return left / right;
        case "^":
          return left ** right;
        default:
          throw new Error(`Unsupported operator ${node.operator}`);
      }
    }
    case "call":
      if (node.callee.kind === "identifier" && node.callee.text === "min") {
        return Math.min(...node.args.map((arg) => evaluate(arg, values)));
      }
      throw new Error("Unsupported test call");
    default:
      throw new Error(`Unsupported test node ${node.kind}`);
  }
}

test("ChaiScript rejects expression comments while preserving quoted markers", () => {
  for (const source of [
    "// leading\n2",
    "2 // middle\n+ 3",
    "2 // trailing",
    "2 //",
    "/* leading */ 2",
    "2 /* middle */ + 3",
    "2 /* trailing */",
    "2 /* unterminated",
    "# leading\n2",
    "2 # middle\n+ 3",
    "2 # trailing",
    "2 #",
    "#! interpreter\n2"
  ]) {
    assert.throws(() => parseExpression(source), ExpressionSyntaxError, source);
  }
  for (const source of ['"//"', '"/* */"', '"#"']) {
    const node = parseExpression(source);
    assert.equal(node.kind, "string");
    assert.equal(source.slice(node.from, node.to), source);
  }
});

test("ChaiScript incomplete and multiline syntax diagnostics identify the offset", () => {
  for (const [source, offset] of [
    ["2 ^", 3],
    ["2 +", 3],
    ["(value", 6],
    ["1 +\n  )", 6],
    ["1 +\r\n  )", 7],
    ['"é" + )', 6]
  ] as const) {
    assert.throws(
      () => parseExpression(source),
      (error) =>
        error instanceof ExpressionSyntaxError && error.offset === offset,
      source
    );
  }
});

test("ChaiScript preserves nested parentheses and prefix source ranges", () => {
  const grouped = parseExpression("  ((value))");
  assert.equal(grouped.kind, "group");
  if (grouped.kind !== "group") return;
  assert.deepEqual([grouped.from, grouped.to], [2, 11]);
  assert.equal(grouped.expression.kind, "group");
  assert.deepEqual([grouped.expression.from, grouped.expression.to], [3, 10]);

  const source = "  - -3";
  const outer = parseExpression(source);
  assert.equal(outer.kind, "unary");
  if (outer.kind !== "unary") return;
  assert.equal(source.slice(outer.from, outer.to), "- -3");
  assert.equal(source.slice(outer.operand.from, outer.operand.to), "-3");
});

test("ChaiScript expression power is right-associative and binds above unary", () => {
  const power = parseExpression("base ^ 2 ^ 3");
  assert.equal(power.kind, "binary");
  if (power.kind !== "binary") return;
  assert.deepEqual([power.from, power.to, power.operator], [0, 12, "^"]);
  assert.equal(power.right.kind, "binary");
  for (const [source, expected] of [
    ["2 ^ 3 ^ 2", 512],
    ["-2 ^ 2", -4],
    ["2 ^ -2", 0.25],
    ["2 + 3 * 4", 14],
    ["(2 + 3) * 4", 20]
  ] as const) {
    assert.equal(evaluate(parseExpression(source), {}), expected, source);
  }
});

test("ChaiScript implicit multiplication retains its precedence and grouping", () => {
  const node = parseExpression("2 x * y");
  assert.equal(node.kind, "binary");
  if (node.kind !== "binary") return;
  assert.equal(node.operator, "*");
  assert.equal(node.left.kind, "implicit");
  const values = { width: 6, m: 10 };
  for (const [source, expected] of [
    ["2/3 m", 1 / 15],
    ["(2.0/3) m", 20 / 3],
    ["width/3 m", 0.2],
    ["2(3+4)", 14],
    ["(2+3) m", 50]
  ] as const) {
    assert.ok(
      Math.abs(evaluate(parseExpression(source, isUnit), values) - expected) <
        1e-10,
      source
    );
  }
  assert.throws(() => parseExpression("2 3"), ExpressionSyntaxError);
});

test("ChaiScript numeric suffixes distinguish units, exponents, and calls", () => {
  const values = { ft: 2, lbf: 3, e: 4, m: 10, minute: 60 };
  for (const [source, expected] of [
    ["2.0ft", 4],
    ["2lbf", 6],
    ["2e", 8],
    ["ft .5", 1],
    ["1e2ft", 200],
    ["m(2)", 20],
    ["2 minute", 120],
    ["minute(2)", 120],
    ["min(2, 3)", 2]
  ] as const) {
    assert.equal(
      evaluate(parseExpression(source, isUnit), values),
      expected,
      source
    );
  }
});

test("expression calls, arrays, members, and indexes retain UTF-16 ranges", () => {
  const source = "[Translation(1 m, 2 m), target.Rotation()][0]";
  const index = parseExpression(source, isUnit);
  assert.equal(index.kind, "index");
  if (index.kind !== "index") return;
  assert.equal(index.receiver.kind, "array");
  assert.equal(source.slice(index.from, index.to), source);
  if (index.receiver.kind !== "array") return;
  assert.equal(index.receiver.items[0].kind, "call");
  assert.equal(index.receiver.items[1].kind, "call");
  const unicode = parseExpression('"😀" + target.Rotation()');
  assert.equal(unicode.kind, "binary");
  if (unicode.kind !== "binary") return;
  assert.equal(unicode.right.from, 7);
});
