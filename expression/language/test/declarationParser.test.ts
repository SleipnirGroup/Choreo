import assert from "node:assert/strict";
import test from "node:test";
import {
  declarationTypeNames,
  parseDeclarationDocument
} from "../src/index.ts";
import type { DeclarationNamespace, TypeDeclaration } from "../src/index.ts";

function typed(node: TypeDeclaration) {
  assert.ok(node.type);
  return node.type;
}

test("parses inferred declarations and recovers after missing semicolons", () => {
  const source = `// 😀
width = 2 m;
namespace robot { origin = Pose(width, 0 m); }
broken = 3 m
next = 4 m;
typed: Length = 5 m;`;
  const result = parseDeclarationDocument(source);
  const width = result.declarations[0] as TypeDeclaration;
  const robot = result.declarations[1] as DeclarationNamespace;
  assert.equal(width.eligible, true);
  assert.equal(width.type, undefined);
  assert.equal(
    source.slice(width.from, width.from + width.name!.length),
    "width"
  );
  assert.equal((robot.declarations[0] as TypeDeclaration).eligible, true);
  assert.equal((result.declarations[2] as TypeDeclaration).eligible, false);
  assert.equal((result.declarations[3] as TypeDeclaration).eligible, true);
  assert.equal((result.declarations[4] as TypeDeclaration).eligible, true);
  assert.equal(result.diagnostics[0].code, "missing-semicolon");
  const comparison = parseDeclarationDocument("result = first == second;");
  assert.equal(comparison.declarations.length, 1);
  assert.equal((comparison.declarations[0] as TypeDeclaration).eligible, true);
});

test("parses multiline declarations, built-in types, and geometry names", () => {
  const source = `speed: LinVel = 3 m / s;
pose: Pose = Pose(1 m, 2 m, 0 rad);
motorCurrent: Current = 12 A;
torque: Quantity("kg * m^2 / s^2") = 3 kg * m^2 / s^2;`;
  const result = parseDeclarationDocument(source);
  assert.equal(result.diagnostics.length, 0);
  assert.equal(result.declarations.length, 4);
  const declarations = result.declarations as TypeDeclaration[];
  assert.ok(declarations.every((declaration) => declaration.eligible));
  assert.deepEqual(
    declarations.map((declaration) => declaration.name),
    ["speed", "pose", "motorCurrent", "torque"]
  );
  assert.deepEqual(typed(declarations[0]), {
    kind: "named",
    name: "LinVel",
    from: 7,
    to: 13
  });
  assert.deepEqual(typed(declarations[1]).kind, "named");
  assert.equal(typed(declarations[2]).kind, "named");
  assert.equal(declarations[0].initializer?.kind, "binary");
  assert.equal(declarations[0].initializer?.from, source.indexOf("3 m"));
  assert.equal(
    source.slice(
      declarations[0].initializer!.from,
      declarations[0].initializer!.to
    ),
    "3 m / s"
  );
  const quantity = typed(declarations[3]);
  assert.equal(quantity.kind, "quantity");
  if (quantity.kind === "quantity") {
    assert.equal(quantity.unitExpression, "kg * m^2 / s^2");
    assert.equal(
      source.slice(quantity.unitSpan.from, quantity.unitSpan.to),
      quantity.unitExpression
    );
  }
  const knownTypes: readonly string[] = declarationTypeNames;
  for (const name of [
    "Number",
    "Length",
    "Torque",
    "MoI",
    "Current",
    "KT",
    "KV"
  ]) {
    assert.ok(knownTypes.includes(name));
  }
});

test("parses nested namespaces and returns UTF-16 ranges", () => {
  const source = `namespace robot {
  mass: Mass = 60 kg;
  namespace geometry {
    offset: Translation = Translation(1 m, 2 m);
  }
}`;
  const result = parseDeclarationDocument(source);
  assert.equal(result.diagnostics.length, 0);
  const root = result.declarations[0] as DeclarationNamespace;
  assert.equal(root.kind, "namespace");
  assert.equal(root.name, "robot");
  assert.deepEqual(root.namespace, ["robot"]);
  const nested = root.declarations[1] as DeclarationNamespace;
  assert.equal(nested.name, "geometry");
  const declaration = nested.declarations[0] as TypeDeclaration;
  assert.deepEqual(declaration.namespace, ["robot", "geometry"]);
  assert.equal(
    source.slice(declaration.from, declaration.to),
    "offset: Translation = Translation(1 m, 2 m);"
  );

  const validUnicode = parseDeclarationDocument(`// 😀\nvalue: Number = 2;`);
  const unicodeDeclaration = validUnicode.declarations[0] as TypeDeclaration;
  assert.equal(unicodeDeclaration.from, 6);
  assert.equal(validUnicode.diagnostics.length, 0);
});

test("comments are ignored between tokens and strings do not start comments", () => {
  const source = `/* before */ torque /* name */ : Quantity(
    "kg * m^2" /* unit */
  ) = /* initializer */ 3 kg * m^2; // after
label: Number = "/* not a comment */"; // trailing
`;
  const result = parseDeclarationDocument(source);
  assert.equal(result.diagnostics.length, 0);
  assert.equal(result.declarations.length, 2);
  const quantity = typed(result.declarations[0] as TypeDeclaration);
  assert.equal(quantity.kind, "quantity");
  assert.equal(
    (quantity as Extract<typeof quantity, { kind: "quantity" }>).name,
    "Quantity"
  );
  assert.equal(result.declarations[1].kind, "declaration");
  assert.equal(
    (result.declarations[1] as TypeDeclaration).initializer?.kind,
    "string"
  );
});

test("reports per-declaration syntax eligibility and recovers at semicolon or brace", () => {
  const source = `bad: Length = ;
good: Number = 2;
namespace nested {
  broken: Quantity("m/s") = 1 + ;
  after: Length = 1 in;
  missing: Mass = 1
}`;
  const result = parseDeclarationDocument(source);
  const top = result.declarations[0] as TypeDeclaration;
  assert.equal(top.eligible, false);
  assert.ok(top.diagnostics.length > 0);
  assert.equal((result.declarations[1] as TypeDeclaration).eligible, true);
  const nested = result.declarations[2] as DeclarationNamespace;
  assert.equal(nested.declarations.length, 3);
  assert.equal((nested.declarations[0] as TypeDeclaration).eligible, false);
  assert.equal((nested.declarations[1] as TypeDeclaration).eligible, true);
  const missing = nested.declarations[2] as TypeDeclaration;
  assert.equal(missing.eligible, false);
  assert.ok(
    missing.diagnostics.some((item) => item.code === "missing-semicolon")
  );
});

test("rejects empty unit annotations and reports unterminated namespaces", () => {
  const result = parseDeclarationDocument(
    'bad: Quantity("") = 1; namespace open { value: Number = 1;'
  );
  assert.equal((result.declarations[0] as TypeDeclaration).eligible, false);
  assert.ok(
    result.diagnostics.some(
      (diagnostic) => diagnostic.code === "invalid-unit-expression"
    )
  );
  assert.ok(
    result.diagnostics.some(
      (diagnostic) => diagnostic.code === "unterminated-namespace"
    )
  );
});

test("validates initializer syntax and recovers to following declarations", () => {
  const source = `invalid: Length = 3 /* preserve offsets */ + * 2;
valid: Length = 28 in;
speed: Quantity("m/s") = 3 m / s;`;
  const result = parseDeclarationDocument(source);
  assert.equal(result.declarations.length, 3);
  const [invalid, valid, speed] = result.declarations as TypeDeclaration[];
  assert.equal(invalid.eligible, false);
  const diagnostic = invalid.diagnostics.find(
    (item) => item.code === "invalid-initializer"
  );
  assert.ok(diagnostic);
  assert.deepEqual(
    [diagnostic.from, diagnostic.to],
    [source.indexOf("* 2"), source.indexOf("* 2") + 1]
  );
  assert.equal(valid.eligible, true);
  assert.equal(speed.eligible, true);
  assert.equal(
    source.slice(speed.initializer!.from, speed.initializer!.to),
    "3 m / s"
  );
});

test("places missing semicolons on the following token without masking errors", () => {
  const source = `// 😀
width: Length = 2 m
bad: Length = 1 + * 2;
valid: Length = 3 m;`;
  const result = parseDeclarationDocument(source);
  const [width, bad, valid] = result.declarations as TypeDeclaration[];
  assert.deepEqual(
    [width.name, bad.name, valid.name],
    ["width", "bad", "valid"]
  );
  const missing = width.diagnostics.find(
    (item) => item.code === "missing-semicolon"
  );
  assert.ok(missing);
  assert.equal(source.slice(missing.from, missing.to), "bad");
  const invalid = bad.diagnostics.find(
    (item) => item.code === "invalid-initializer"
  );
  assert.ok(invalid);
  assert.equal(source.slice(invalid.from, invalid.to), "*");
  assert.equal(valid.eligible, true);

  const incomplete = parseDeclarationDocument("width: Length = 1 + *");
  assert.ok(
    incomplete.diagnostics.some((item) => item.code === "invalid-initializer")
  );
  const eof = incomplete.diagnostics.find(
    (item) => item.code === "missing-semicolon"
  );
  assert.deepEqual([eof?.from, eof?.to], [21, 21]);
});

test("recovers before namespaces and marks a closing brace", () => {
  const source = `width: Length = 2 m
namespace field { height: Length = 3 m
}`;
  const result = parseDeclarationDocument(source);
  const width = result.declarations[0] as TypeDeclaration;
  const namespace = result.declarations[1] as DeclarationNamespace;
  const height = namespace.declarations[0] as TypeDeclaration;
  const ranges = [width, height].map((node) =>
    node.diagnostics.find((item) => item.code === "missing-semicolon")
  );
  assert.deepEqual(
    ranges.map((item) => source.slice(item!.from, item!.to)),
    ["namespace", "}"]
  );
});

test("accepts a catalog unit predicate for initializers", () => {
  const source = `speed: Quantity("meters / seconds") = 3 meters / seconds;`;
  const result = parseDeclarationDocument(source, {
    isUnit: (name) => name === "meters" || name === "seconds"
  });
  assert.equal(result.diagnostics.length, 0);
  assert.equal((result.declarations[0] as TypeDeclaration).eligible, true);
});

test("keeps unit text opaque and retains names in malformed declarations", () => {
  const result = parseDeclarationDocument(
    'speed: Quantity("kg/m3") = 1; owned: = 2; owned: Length = 3 m;'
  );
  const [speed, malformed, duplicate] =
    result.declarations as TypeDeclaration[];
  assert.equal(speed.eligible, true);
  assert.equal(speed.type?.kind, "quantity");
  if (speed.type?.kind === "quantity") {
    assert.equal(speed.type.unitExpression, "kg/m3");
  }
  assert.equal(malformed.name, "owned");
  assert.equal(malformed.eligible, false);
  assert.equal(duplicate.name, "owned");
  assert.equal(
    (
      parseDeclarationDocument("Length width = 2 m;")
        .declarations[0] as TypeDeclaration
    ).eligible,
    false
  );
});

test("recovers after an unterminated unit string", () => {
  const result = parseDeclarationDocument(
    'broken: Quantity("m/s; valid: Length = 2 m;'
  );
  assert.ok(
    result.diagnostics.some((item) => item.code === "unterminated-string")
  );
  const [broken, valid] = result.declarations as TypeDeclaration[];
  assert.equal(broken.name, "broken");
  assert.equal(broken.eligible, false);
  assert.equal(valid.name, "valid");
  assert.equal(valid.eligible, true);
});

test("propagates unexpected catalog failures", () => {
  const failure = new Error("catalog unavailable");
  assert.throws(
    () =>
      parseDeclarationDocument('length: Quantity("m") = 1 m;', {
        isUnit: () => {
          throw failure;
        }
      }),
    (error) => error === failure
  );
});

test("ignores empty declarations between valid declarations", () => {
  const result = parseDeclarationDocument(
    "; width: Length = 1 m; ; namespace field { ; height: Length = 2 m; }"
  );
  assert.deepEqual(result.diagnostics, []);
  assert.equal(result.declarations.length, 2);
  const namespace = result.declarations[1] as DeclarationNamespace;
  assert.equal(namespace.declarations.length, 1);
});
