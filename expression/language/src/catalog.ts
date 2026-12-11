import {
  dimensionsEqual,
  type ScalarDimension
} from "@choreo/expression-types";
import type { Expression } from "./parser.ts";

/** A declared expression type and optional quantity dimension. */
export interface ExpressionType {
  /** Type name, possibly an alias in the catalog. */
  name: string;
  /** Known quantity dimensions; omitted when unknown. */
  dimension?: ScalarDimension;
}

/** A function or method overload available to expression editors. */
export interface ExpressionFunction {
  /** Function or method name. */
  name: string;
  /** Declared result type. */
  returnType: string;
  /** Parameter types; methods include the receiver first. */
  parameterTypes: string[];
  /** Optional parameter names corresponding to the types. */
  parameterNames: string[];
  /** Whether the overload accepts additional arguments. */
  variadic: boolean;
  /** Whether the first parameter is a method receiver. */
  isMethod: boolean;
}

/** Host-provided declarations used without evaluating variable values. */
export interface ExpressionCatalog {
  /** Declared variables keyed by qualified name. */
  variables: Record<string, ExpressionType>;
  /** Available units keyed by name. */
  units: Record<string, ExpressionType>;
  /** Type aliases and their canonical types. */
  types: Record<string, ExpressionType>;
  /** Available function and method overloads. */
  functions: ExpressionFunction[];
}

/**
 * Resolves a declared type alias and removes zero dimension exponents.
 * @param type - Declared type.
 * @param catalog - Expression declarations.
 * @returns Canonical type with normalized dimensions.
 */
export function canonical(
  type: ExpressionType,
  catalog: ExpressionCatalog
): ExpressionType {
  const resolved = Object.hasOwn(catalog.types, type.name)
    ? catalog.types[type.name]
    : type;
  if (!resolved.dimension) {
    return resolved;
  }
  return {
    ...resolved,
    dimension: Object.fromEntries(
      Object.entries(resolved.dimension).filter(
        ([, exponent]) => exponent !== 0
      )
    )
  };
}

/**
 * Checks whether a known type can satisfy a parameter.
 * @param parameter - Declared parameter type.
 * @param actual - Inferred argument type, if known.
 * @param catalog - Expression declarations.
 * @returns True when the argument is compatible or its type is unknown.
 */
export function accepts(
  parameter: string,
  actual: ExpressionType | undefined,
  catalog: ExpressionCatalog
): boolean {
  if (!actual || parameter === "dynamic") return true;
  const expected = canonical({ name: parameter }, catalog);
  const resolved = canonical(actual, catalog);
  return (
    expected.name === resolved.name &&
    (!expected.dimension ||
      !resolved.dimension ||
      dimensionsEqual(expected.dimension, resolved.dimension))
  );
}

/**
 * Extracts a qualified identifier path from a syntax node.
 * @param node - Expression syntax node.
 * @returns The qualified name, or undefined for non-name expressions.
 */
export function memberPath(node: Expression): string | undefined {
  if (node.kind === "identifier") return node.text;
  if (node.kind === "member") {
    const parent = memberPath(node.receiver);
    return parent ? `${parent}.${node.name}` : undefined;
  }
  return undefined;
}

/** A callable name, receiver, and explicit arguments. */
export interface ExpressionCall {
  name: string;
  receiver?: Expression;
  args: Expression[];
}

/**
 * Describes a function or method call in a syntax tree.
 * @param node - Expression syntax node.
 * @returns Call details, or undefined if the node is not callable.
 */
export function readCall(node: Expression): ExpressionCall | undefined {
  if (node.kind === "member") {
    return { name: node.name, receiver: node.receiver, args: [] };
  }
  if (node.kind !== "call") return undefined;
  if (node.callee.kind === "identifier") {
    return { name: node.callee.text, args: node.args };
  }
  if (node.callee.kind === "member") {
    return {
      name: node.callee.name,
      receiver: node.callee.receiver,
      args: node.args
    };
  }
  return undefined;
}

/**
 * Selects overloads matching a call's name and receiver.
 * @param call - Function or method call.
 * @param catalog - Expression declarations.
 * @param depth - Current inference depth.
 * @returns Compatible overloads.
 */
export function callOverloads(
  call: ExpressionCall,
  catalog: ExpressionCatalog,
  depth = 0
): ExpressionFunction[] {
  if (depth > 64) return [];
  const receiver =
    call.receiver && inferType(call.receiver, catalog, depth + 1);
  return catalog.functions.filter(
    (fn) =>
      fn.name === call.name &&
      (!call.receiver ||
        (receiver &&
          fn.parameterTypes.length > 0 &&
          accepts(fn.parameterTypes[0], receiver, catalog)))
  );
}

/**
 * Infers a type and dimension without evaluating variable values.
 * @param node - Expression syntax node.
 * @param catalog - Expression declarations.
 * @param depth - Current inference depth.
 * @returns The inferred type, or undefined when unknown or ambiguous.
 */
export function inferType(
  node: Expression,
  catalog: ExpressionCatalog,
  depth = 0
): ExpressionType | undefined {
  if (depth > 64) return undefined;
  const path = memberPath(node);
  if (path) {
    const declared = Object.hasOwn(catalog.variables, path)
      ? catalog.variables[path]
      : Object.hasOwn(catalog.units, path)
        ? catalog.units[path]
        : undefined;
    if (declared) return canonical(declared, catalog);
    if (path === "true" || path === "false") return { name: "Boolean" };
  }
  const call = readCall(node);
  if (call) {
    let result: ExpressionType | undefined;
    const offset = call.receiver ? 1 : 0;
    for (const fn of callOverloads(call, catalog, depth + 1)) {
      if (
        !fn.variadic &&
        fn.parameterTypes.length !== call.args.length + offset
      )
        continue;
      if (
        !fn.variadic &&
        call.args.some(
          (arg, index) =>
            !accepts(
              fn.parameterTypes[index + offset],
              inferType(arg, catalog, depth + 1),
              catalog
            )
        )
      )
        continue;
      if (fn.returnType === "dynamic") continue;
      const current = canonical({ name: fn.returnType }, catalog);
      if (
        result &&
        (result.name !== current.name ||
          Boolean(result.dimension) !== Boolean(current.dimension) ||
          (result.dimension &&
            current.dimension &&
            !dimensionsEqual(result.dimension, current.dimension)))
      )
        return undefined;
      result = current;
    }
    return result;
  }
  if (node.kind === "number") return { name: "Quantity", dimension: {} };
  if (node.kind === "group")
    return inferType(node.expression, catalog, depth + 1);
  if (node.kind === "unary") {
    return node.operator === "!"
      ? { name: "Boolean" }
      : inferType(node.operand, catalog, depth + 1);
  }
  if (node.kind === "array") return { name: "Vector" };
  if (node.kind !== "binary" && node.kind !== "implicit") return undefined;
  const left = inferType(node.left, catalog, depth + 1);
  const right = inferType(node.right, catalog, depth + 1);
  if (!left || !right) return undefined;
  if (["==", "!=", "<", ">", "<=", ">="].includes(node.operator))
    return { name: "Boolean" };
  if (left.name !== "Quantity" || right.name !== "Quantity") {
    return left.name === right.name ? left : undefined;
  }
  if (!left.dimension || !right.dimension) return { name: "Quantity" };
  const dimension: ScalarDimension = { ...left.dimension };
  if (node.operator === "^") {
    if (node.right.kind !== "number") return undefined;
    const power = Number(node.right.text);
    if (!Number.isInteger(power) || Math.abs(power) > 16) return undefined;
    for (const [name, exponent] of Object.entries(dimension)) {
      const result = exponent * power;
      if (result < -2147483648 || result > 2147483647) return undefined;
      dimension[name as keyof ScalarDimension] = result;
    }
  } else if (node.operator === "*" || node.operator === "/") {
    for (const [name, exponent] of Object.entries(right.dimension)) {
      const key = name as keyof ScalarDimension;
      const result =
        (dimension[key] ?? 0) + (node.operator === "/" ? -exponent : exponent);
      if (result < -2147483648 || result > 2147483647) return undefined;
      dimension[key] = result;
    }
  } else if (!dimensionsEqual(left.dimension, right.dimension)) {
    return undefined;
  }
  return canonical({ name: "Quantity", dimension }, catalog);
}
