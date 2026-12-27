import assert from "node:assert/strict";
import test from "node:test";
import {
  completeExpression,
  expressionInlayHints,
  type ExpressionCatalog,
  type ExpressionFunction
} from "../src/index.ts";

const fn = (
  name: string,
  returnType: string,
  parameterTypes: string[],
  parameterNames: string[] = [],
  isMethod = false
): ExpressionFunction => ({
  name,
  returnType,
  parameterTypes,
  parameterNames,
  isMethod,
  variadic: false
});

const catalog: ExpressionCatalog = {
  types: {
    Length: { name: "Quantity", dimension: { meter: 1 } },
    Angle: { name: "Quantity", dimension: { radian: 1 } },
    double: { name: "Quantity", dimension: {} }
  },
  units: {
    m: { name: "Quantity", dimension: { meter: 1 } },
    rad: { name: "Quantity", dimension: { radian: 1 } },
    rpm: { name: "Quantity", dimension: { radian: 1, second: -1 } }
  },
  variables: { target: { name: "Pose" }, "field.origin": { name: "Pose" } },
  functions: [
    fn("Pose", "Pose", []),
    fn("Pose", "Pose", ["Angle"], ["heading"]),
    fn("Pose", "Pose", ["Translation", "Angle"], ["translation", "heading"]),
    fn(
      "Pose",
      "Pose",
      ["Translation", "Rotation"],
      ["translation", "rotation"]
    ),
    fn("Pose", "Pose", ["Length", "Length", "Angle"], ["x", "y", "heading"]),
    fn("Translation", "Translation", ["Length", "Length"], ["x", "y"]),
    fn("Angle", "Rotation", ["Translation"]),
    fn("Radians", "Angle", ["Rotation"]),
    fn("X", "Length", ["Pose"]),
    fn("RotateBy", "Pose", ["Pose", "Rotation"])
  ]
};

function complete(
  expression: string,
  cursor = expression.length,
  manual = false
) {
  return completeExpression(
    { expression, cursor, manual, expected: { name: "Pose" } },
    catalog
  );
}

test("syntax diagnostics retain UTF-16 offsets for editor decorations", () => {
  const result = complete('"😀" ?');
  assert.equal(result.syntaxDiagnostic, "Unexpected character");
  assert.equal(result.syntaxDiagnosticOffset, 5);
  assert.equal(result.syntaxDiagnosticEndOffset, 6);
  const unterminated = complete('1 + "hello😀');
  assert.equal(unterminated.syntaxDiagnostic, "Unterminated string");
  assert.equal(unterminated.syntaxDiagnosticOffset, 4);
  assert.equal(unterminated.syntaxDiagnosticEndOffset, 12);
});

test("argument diagnostics identify the incompatible argument range", () => {
  const expression = "Pose(1 m, 2 rad, 0 rad)";
  const result = complete(expression);
  assert.match(result.argumentDiagnostic ?? "", /argument 2/);
  assert.deepEqual(result.argumentDiagnosticRange, {
    from: expression.indexOf("2 rad"),
    to: expression.indexOf("2 rad") + "2 rad".length
  });
  const nested = "Pose(Translation(1 rad, 2 m), 0 rad)";
  const nestedResult = complete(nested);
  assert.deepEqual(nestedResult.argumentDiagnosticRange, {
    from: nested.indexOf("1 rad"),
    to: nested.indexOf("1 rad") + "1 rad".length
  });
});

test("native completion cases: method receivers and overload argument types", () => {
  assert.ok(
    complete("Translation(0 m, 0 m).Angle().").items.some(
      (item) => item.label === "Radians"
    )
  );
  assert.deepEqual(complete("1 m.").items, []);
  const result = complete("Pose(Translation(1 m, 2 m), ");
  assert.equal(result.signatures.length, 2);
  assert.ok(
    result.signatures.some(({ label }) => label.includes("heading: Angle"))
  );
  assert.ok(
    result.signatures.some(({ label }) => label.includes("rotation: Rotation"))
  );
  assert.equal(result.activeParameter, 1);
});

test("native completion cases: units and replacement ranges", () => {
  const result = complete("Pose(1 m, 2 m, 0 r");
  assert.ok(result.items.some((item) => item.label === "rad"));
  assert.ok(!result.items.some((item) => item.label === "rpm"));
  for (const expression of [
    "1rzzz",
    ".5r",
    "1.25r",
    "1e3r",
    "1E+3r",
    "1e-3r"
  ]) {
    const cursor = expression === "1rzzz" ? 2 : expression.length;
    const suggestion = completeExpression(
      { expression, cursor, manual: false, expected: { name: "Angle" } },
      catalog
    ).items.find((item) => item.label === "rad");
    assert.ok(suggestion, expression);
    assert.equal(
      suggestion.edit.start,
      expression === "1rzzz" ? 1 : expression.length - 1
    );
    assert.equal(suggestion.edit.end, expression.length);
  }
});

test("native completion cases: namespaces, collisions, and constructor snippets", () => {
  assert.ok(
    complete("target.R").items.some((item) => item.label === "RotateBy")
  );
  const field = complete("field.or").items.find(
    (item) => item.label === "field.origin"
  );
  assert.deepEqual(field?.edit, {
    start: 0,
    end: 8,
    text: "field.origin",
    cursor: 12
  });
  const pose = complete("Pos").items.find(
    (item) => item.label === "Pose(x, y, heading)"
  );
  assert.equal(pose?.edit.text, "Pose(0 m, 0 m, 0 rad)");
  assert.deepEqual(
    pose?.edit.tabstops?.map(({ start, end }) => [start, end]),
    [
      [5, 8],
      [10, 13],
      [15, 20]
    ]
  );
});

test("does not offer completion inside quoted strings", () => {
  assert.deepEqual(complete('"tar').items, []);
  assert.deepEqual(complete('"target"', 4).items, []);
});

test("inlay hints include only unambiguous matching parameter names", () => {
  assert.deepEqual(expressionInlayHints("Pose(1 m, 2 m, 0 rad)", catalog), [
    { position: 5, label: "x" },
    { position: 10, label: "y" },
    { position: 15, label: "heading" }
  ]);
  assert.deepEqual(expressionInlayHints("Pose(1 m,", catalog), []);
  assert.deepEqual(expressionInlayHints("Pose(, 2 m, 0 rad)", catalog), [
    { position: 5, label: "x" },
    { position: 7, label: "y" },
    { position: 12, label: "heading" }
  ]);
  assert.deepEqual(expressionInlayHints("Pose(1 m, , 0 rad)", catalog), [
    { position: 5, label: "x" },
    { position: 10, label: "y" },
    { position: 12, label: "heading" }
  ]);
  const ambiguous = {
    ...catalog,
    functions: [
      fn("f", "Pose", ["Length"], ["distance"]),
      fn("f", "Pose", ["Length"], ["width"])
    ]
  };
  assert.deepEqual(expressionInlayHints("f(1 m)", ambiguous), []);
  const ambiguousEmpty = {
    ...catalog,
    functions: [
      fn("f", "Pose", ["Length", "Length"], ["distance", "y"]),
      fn("f", "Pose", ["Length", "Length"], ["width", "y"])
    ]
  };
  assert.deepEqual(expressionInlayHints("f(, 2 m)", ambiguousEmpty), [
    { position: 4, label: "y" }
  ]);
});

test("inlay hints survive an unfinished member access", () => {
  const expected = [
    { position: 5, label: "x" },
    { position: 10, label: "y" },
    { position: 15, label: "heading" }
  ];
  for (const suffix of [".", ". ", "::"]) {
    assert.deepEqual(
      expressionInlayHints(`Pose(1 m, 2 m, 0 rad)${suffix}`, catalog),
      expected
    );
  }
  const nested = "Pose(Translation(1 m, 2 m)., 0 rad)";
  const hints = expressionInlayHints(nested, catalog);
  assert.ok(
    hints.some(({ position, label }) => position === 17 && label === "x")
  );
  assert.ok(
    hints.some(({ position, label }) => position === 22 && label === "y")
  );
  assert.ok(
    hints.some(
      ({ position, label }) =>
        position === nested.indexOf("0 rad") && label === "heading"
    )
  );
  assert.deepEqual(
    expressionInlayHints("Pose(1 m, 2 m, 0 rad). + 1", catalog),
    []
  );
});

test("native completion cases: dimensions follow implicit multiplication precedence", () => {
  const withCheck = {
    ...catalog,
    functions: [...catalog.functions, fn("Check", "Quantity", ["Length"])]
  };
  const analyze = (expression: string) =>
    completeExpression(
      { expression, cursor: expression.length, manual: false },
      withCheck
    );
  assert.match(
    analyze("Pose(1 m / m, 2 m, 0 rad)").argumentDiagnostic ?? "",
    /argument 1: expected Length.*dimensionless/
  );
  assert.match(
    analyze("Check(2 / 3 m)").argumentDiagnostic ?? "",
    /argument 1: expected Length/
  );
  assert.equal(analyze("Check((2 / 3) m)").argumentDiagnostic, undefined);
  const overflow = "Check((((((((m^16)^16)^16)^16)^16)^16)^16)^16)";
  assert.equal(analyze(overflow).argumentDiagnostic, undefined);
});

test("native completion cases: source edits preserve existing calls and UTF-16 offsets", () => {
  const existing = "Pos(0 m, 0 m, 0 rad)";
  const match = complete(existing, 3, true).items.find(
    (item) => item.label === "Pose"
  );
  assert.deepEqual(match?.edit, { start: 0, end: 3, text: "Pose", cursor: 4 });
  const unicode = '"😀" + Pos';
  const item = complete(unicode).items.find(
    (candidate) => candidate.label === "Pose(x, y, heading)"
  );
  assert.equal(item?.edit.start, 7);
  assert.equal(item?.edit.end, 10);
  assert.throws(() => complete("Pose", 5), RangeError);
  assert.throws(() => complete('"😀"', 2), RangeError);
  const spaced = complete("field . ori").items.find(
    (candidate) => candidate.label === "field.origin"
  );
  assert.equal(spaced?.edit.start, 0);
  assert.equal(spaced?.edit.text, "field.origin");
});

test("native completion cases: unknown dimensions and signed suffixes", () => {
  const withUnknown = {
    ...catalog,
    units: { ...catalog.units, r_unknown: { name: "Quantity" } }
  };
  const expression = "Pose(1 m, 2 m, (-0) r";
  const result = completeExpression(
    { expression, cursor: expression.length, manual: false },
    withUnknown
  );
  assert.ok(result.items.some((item) => item.label === "rad"));
  assert.ok(result.items.some((item) => item.label === "r_unknown"));
  assert.ok(!result.items.some((item) => item.label === "rpm"));
});

test("constructor overloads preserve distinct parameter types and typed defaults", () => {
  const constructors = {
    ...catalog,
    functions: [
      fn("Ellipse", "Ellipse", ["Translation", "Length"], ["center", "radius"]),
      fn("Ellipse", "Ellipse", ["Translation", "double"], ["center", "radius"])
    ]
  };
  const result = completeExpression(
    { expression: "Ell", cursor: 3, manual: true },
    constructors
  );
  assert.deepEqual(
    result.items.map((item) => [item.label, item.edit.text]),
    [
      [
        "Ellipse(center: Translation, radius: Length)",
        "Ellipse(Translation(0 m, 0 m), 1 m)"
      ],
      [
        "Ellipse(center: Translation, radius: double)",
        "Ellipse(Translation(0 m, 0 m), 1)"
      ]
    ]
  );
});

test("completes polygon-from-rectangle with a valid default", () => {
  const result = completeExpression(
    { expression: "Pol", cursor: 3, manual: true },
    {
      ...catalog,
      functions: [fn("Polygon", "Polygon", ["Rectangle"], ["rectangle"])]
    }
  );
  assert.ok(
    result.items.some(
      (item) =>
        item.label === "Polygon(rectangle)" &&
        item.edit.text === "Polygon(Rectangle(1 m, 1 m))"
    )
  );
});

test("native completion cases: member collisions and cursor sentinel identifiers", () => {
  const withCollisions: ExpressionCatalog = {
    ...catalog,
    variables: {
      ...catalog.variables,
      R: { name: "Quantity" },
      __choreo_completion_cursor: { name: "Quantity", dimension: { meter: 1 } }
    },
    functions: [
      ...catalog.functions,
      fn("R", "Quantity", ["Rotation"]),
      fn("Rotation", "Rotation", ["Pose"], [], true)
    ]
  };
  const run = (expression: string) =>
    completeExpression(
      { expression, cursor: expression.length, manual: false },
      withCollisions
    );
  assert.ok(run("target.R").items.some((item) => item.label === "RotateBy"));
  assert.ok(
    run("Pose(__choreo_completion_cursor, 0 m, 0 rad).R").items.some(
      (item) => item.label === "Rotation"
    )
  );
  assert.deepEqual(run("Pose().X().").items, []);
});

test("native completion cases: unit calls and numeric overloads", () => {
  const withFunctions: ExpressionCatalog = {
    ...catalog,
    functions: [
      ...catalog.functions,
      fn("Check", "Quantity", ["Length"]),
      fn("m", "Quantity", ["double"]),
      fn("min", "Length", ["double"]),
      fn("Rotation", "Rotation", ["double", "double"], ["cos", "sin"])
    ]
  };
  for (const expression of ["Check(m(2))", "Check(min(2))"]) {
    const result = completeExpression(
      { expression, cursor: expression.length, manual: false },
      withFunctions
    );
    assert.equal(result.syntaxDiagnostic, undefined);
    assert.equal(result.argumentDiagnostic, undefined);
  }
  const expression = "Rotation(1, ";
  const result = completeExpression(
    { expression, cursor: expression.length, manual: false },
    withFunctions
  );
  assert.ok(
    result.signatures.some(({ label }) =>
      label.includes("cos: double, sin: double")
    )
  );
});

test("native completion cases: missing names and duplicate constructor signatures", () => {
  const constructors: ExpressionCatalog = {
    ...catalog,
    functions: [
      fn("Translation", "Translation", ["Length", "Length"]),
      fn("Translation", "Translation", ["Length", "Length"], ["x", "y"]),
      fn("Translation", "Translation", ["Length", "Angle"])
    ]
  };
  const result = completeExpression(
    { expression: "Tra", cursor: 3, manual: true },
    constructors
  );
  assert.deepEqual(
    result.items.map(({ label }) => label),
    ["Translation(x, y)", "Translation(Length, Angle)"]
  );
  assert.equal(result.items[1].edit.text, "Translation(0 m, 0 rad)");
});
