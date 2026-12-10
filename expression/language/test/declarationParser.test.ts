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

test("parses multiline declarations, built-in types, and geometry names", () => {
  const source = `LinVel speed = 3 m / s;
Pose pose = Pose(1 m, 2 m, 0 rad);
Current motorCurrent = 12 A;
Quantity<kg * m^2 / s^2> torque = 3 kg * m^2 / s^2;`;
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
    from: 0,
    to: 6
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
  Mass mass = 60 kg;
  namespace geometry {
    Translation offset = Translation(1 m, 2 m);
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
    "Translation offset = Translation(1 m, 2 m);"
  );

  const validUnicode = parseDeclarationDocument(`// 😀\nNumber value = 2;`);
  const unicodeDeclaration = validUnicode.declarations[0] as TypeDeclaration;
  assert.equal(unicodeDeclaration.from, 6);
  assert.equal(validUnicode.diagnostics.length, 0);
});

test("comments are ignored between tokens and strings do not start comments", () => {
  const source = `/* before */ Quantity<
    kg /* unit */ * m^2 // line comment
  > /* type/name */ torque = /* initializer */ 3 kg * m^2; // after
Number label = "/* not a comment */"; // trailing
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
  const source = `Length bad = ;
Number good = 2;
namespace nested {
  Quantity<m/s> broken = 1 + ;
  Length after = 1 in;
  Mass missing = 1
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

test("rejects malformed unit expressions and reports unterminated namespaces", () => {
  const result = parseDeclarationDocument(
    "Quantity<kg + *> bad = 1; namespace open { Number value = 1;"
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
  const source = `Length invalid = 3 /* preserve offsets */ + * 2;
Length valid = 28 in;
Quantity<m/s> speed = 3 m / s;`;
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

test("accepts a catalog unit predicate for initializers and Quantity types", () => {
  const source = `Quantity<meters / seconds> speed = 3 meters / seconds;`;
  const result = parseDeclarationDocument(source, {
    isUnit: (name) => name === "meters" || name === "seconds"
  });
  assert.equal(result.diagnostics.length, 0);
  assert.equal((result.declarations[0] as TypeDeclaration).eligible, true);
});

test("propagates unexpected catalog failures", () => {
  const failure = new Error("catalog unavailable");
  assert.throws(
    () =>
      parseDeclarationDocument("Quantity<m> length = 1 m;", {
        isUnit: () => {
          throw failure;
        }
      }),
    (error) => error === failure
  );
});

test("ignores empty declarations between valid declarations", () => {
  const result = parseDeclarationDocument(
    "; Length width = 1 m; ; namespace field { ; Length height = 2 m; }"
  );
  assert.deepEqual(result.diagnostics, []);
  assert.equal(result.declarations.length, 2);
  const namespace = result.declarations[1] as DeclarationNamespace;
  assert.equal(namespace.declarations.length, 1);
});
