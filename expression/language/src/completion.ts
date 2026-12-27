import {
  dimensionsEqual,
  type CompletionItem,
  type CompletionRequest,
  type CompletionResult,
  type ScalarDimension
} from "@choreo/expression-types";
import {
  accepts,
  callOverloads,
  canonical,
  inferType,
  memberPath,
  readCall,
  type ExpressionCall,
  type ExpressionCatalog,
  type ExpressionFunction,
  type ExpressionType
} from "./catalog.ts";
import {
  ExpressionSyntaxError,
  parseExpression,
  type Expression
} from "./parser.ts";

/** Completion request with an optional expected result type. */
export interface LocalCompletionRequest extends CompletionRequest {
  /** Expected result type when not inside a function argument. */
  expected?: ExpressionType;
}

/** A parameter name displayed before an argument at a UTF-16 offset. */
export interface ExpressionInlayHint {
  /** Offset before the argument. */
  position: number;
  /** Parameter name without punctuation. */
  label: string;
}

interface Context {
  path: Expression[];
  call?: ExpressionCall;
  argumentIndex?: number;
  member?: Extract<Expression, { kind: "member" }>;
  unit: boolean;
}

/**
 * Lists syntax children in source order.
 * @param node - Parent expression.
 * @returns Direct child expressions.
 */
function children(node: Expression): Expression[] {
  switch (node.kind) {
    case "group":
      return [node.expression];
    case "unary":
      return [node.operand];
    case "binary":
    case "implicit":
      return [node.left, node.right];
    case "member":
      return [node.receiver];
    case "call":
      return [node.callee, ...node.args];
    case "index":
      return [node.receiver, node.index];
    case "array":
      return node.items;
    default:
      return [];
  }
}

/**
 * Finds the temporary cursor marker in a subtree.
 * @param node - Expression subtree.
 * @param marker - Unique cursor marker.
 * @returns Whether the subtree contains the marker.
 */
function contains(node: Expression, marker: string): boolean {
  return (
    (node.kind === "identifier" && node.text === marker) ||
    (node.kind === "member" && node.name === marker) ||
    children(node).some((child) => contains(child, marker))
  );
}

/**
 * Finds the marker's call, receiver, and unit context.
 * @param root - Recovered expression tree.
 * @param marker - Unique cursor marker.
 * @returns Cursor context if the marker is present.
 */
function cursorContext(root: Expression, marker: string): Context | undefined {
  const path: Expression[] = [];
  function visit(node: Expression): boolean {
    path.push(node);
    if (
      (node.kind === "identifier" && node.text === marker) ||
      (node.kind === "member" && node.name === marker)
    )
      return true;
    for (const child of children(node)) {
      if (visit(child)) return true;
    }
    path.pop();
    return false;
  }
  if (!visit(root)) return undefined;
  const last = path[path.length - 1];
  const member =
    last.kind === "member" && last.name === marker ? last : undefined;
  const parent = path[path.length - 2];
  const numeric = (node: Expression): boolean =>
    node.kind === "number" ||
    (node.kind === "group" && numeric(node.expression)) ||
    (node.kind === "unary" &&
      ["+", "-"].includes(node.operator) &&
      numeric(node.operand));
  const unit = Boolean(
    parent &&
    parent.kind === "implicit" &&
    numeric(parent.left) &&
    parent.right === last &&
    last.kind === "identifier"
  );
  for (let index = path.length - 1; index >= 0; index -= 1) {
    const call = readCall(path[index]);
    if (!call || call.name === marker) continue;
    const argumentIndex = call.args.findIndex((argument) =>
      contains(argument, marker)
    );
    if (argumentIndex >= 0) return { path, call, argumentIndex, member, unit };
  }
  return { path, member, unit };
}

/**
 * Supplies closing delimiters for incomplete input during cursor recovery.
 * @param source - Expression prefix to recover.
 * @returns Closing delimiters in nesting order.
 */
function closingDelimiters(source: string): string {
  const stack: string[] = [];
  let quote = "";
  let escaped = false;
  for (const character of source) {
    if (quote) {
      if (escaped) escaped = false;
      else if (character === "\\") escaped = true;
      else if (character === quote) quote = "";
    } else if (character === '"' || character === "'") quote = character;
    else if (character === "(") stack.push(")");
    else if (character === "[") stack.push("]");
    else if (
      (character === ")" || character === "]") &&
      stack.at(-1) === character
    )
      stack.pop();
  }
  return stack.reverse().join("");
}

/**
 * Checks whether a prefix ends within a quoted literal.
 * @param source - Expression prefix.
 * @returns True when the cursor is within a string.
 */
function inString(source: string): boolean {
  let quote = "";
  let escaped = false;
  for (const character of source) {
    if (quote) {
      if (escaped) escaped = false;
      else if (character === "\\") escaped = true;
      else if (character === quote) quote = "";
    } else if (character === '"' || character === "'") quote = character;
  }
  return Boolean(quote);
}

/**
 * Finds the identifier to replace, preserving adjacent numeric literals.
 * @param source - Expression text.
 * @param cursor - UTF-16 cursor position.
 * @returns Replacement bounds and typed prefix.
 */
function tokenRange(
  source: string,
  cursor: number
): { from: number; to: number; prefix: string } {
  let from = cursor;
  let to = cursor;
  while (from > 0 && /[A-Za-z_0-9]/.test(source[from - 1])) from -= 1;
  while (to < source.length && /[A-Za-z_0-9]/.test(source[to])) to += 1;
  if (from < cursor && /\d/.test(source[from])) {
    const number = /^(?:\d+\.\d+|\.\d+|\d+)(?:[eE][+-]?\d+)?/.exec(
      source.slice(from)
    );
    if (
      number &&
      from + number[0].length <= cursor &&
      from + number[0].length < to
    ) {
      from += number[0].length;
    }
  }
  return { from, to, prefix: source.slice(from, cursor) };
}

/**
 * Removes numeric overloads made redundant by a quantity overload.
 * @param functions - Candidate overloads.
 * @returns Overloads suitable for display.
 */
function readable(functions: ExpressionFunction[]): ExpressionFunction[] {
  const numeric = new Set(["float", "double", "long_double"]);
  return functions.filter(
    (fn) =>
      !functions.some((other) => {
        if (other.parameterTypes.length !== fn.parameterTypes.length)
          return false;
        let replaced = false;
        for (let i = 0; i < fn.parameterTypes.length; i += 1) {
          if (
            other.parameterTypes[i] === "Quantity" &&
            numeric.has(fn.parameterTypes[i])
          )
            replaced = true;
          else if (other.parameterTypes[i] !== fn.parameterTypes[i])
            return false;
        }
        return replaced;
      })
  );
}

/**
 * Checks whether each parameter has display metadata.
 * @param fn - Candidate overload.
 * @returns True when all parameter names are present.
 */
function hasNames(fn: ExpressionFunction): boolean {
  return (
    fn.parameterNames.length === fn.parameterTypes.length &&
    fn.parameterNames.every(Boolean)
  );
}

/**
 * Formats an overload and its parameter ranges.
 * @param fn - Candidate overload.
 * @param offset - Number of hidden receiver parameters.
 * @returns Display signature with UTF-16 ranges.
 */
function signature(
  fn: ExpressionFunction,
  offset: number
): CompletionResult["signatures"][number] {
  let label = `${fn.name}(`;
  const parameters: { label: [number, number] }[] = [];
  for (let index = offset; index < fn.parameterTypes.length; index += 1) {
    if (parameters.length) label += ", ";
    const start = label.length;
    label += `${hasNames(fn) ? `${fn.parameterNames[index]}: ` : ""}${fn.parameterTypes[index]}`;
    parameters.push({ label: [start, label.length] });
  }
  if (fn.variadic) {
    if (parameters.length) label += ", ";
    const start = label.length;
    label += "...";
    parameters.push({ label: [start, label.length] });
  }
  return { label: `${label}) -> ${fn.returnType}`, parameters };
}

/**
 * Formats nonzero base-unit exponents.
 * @param dimension - Sparse base-unit exponents.
 * @returns Human-readable dimension.
 */
function dimensionLabel(dimension: ScalarDimension): string {
  return (
    Object.entries(dimension)
      .filter(([, value]) => value !== 0)
      .sort(([left], [right]) => left.localeCompare(right))
      .map(([name, value]) => (value === 1 ? name : `${name}^${value}`))
      .join(" ") || "dimensionless"
  );
}

/**
 * Detects a statically incompatible function argument.
 * @param root - Parsed expression.
 * @param catalog - Expression declarations.
 * @returns A diagnostic, if a mismatch is known.
 */
function diagnostic(
  root: Expression,
  catalog: ExpressionCatalog
): { message: string; from: number; to: number } | undefined {
  const call = readCall(root);
  if (call) {
    const offset = call.receiver ? 1 : 0;
    let candidates = callOverloads(call, catalog).filter(
      (fn) =>
        fn.variadic || fn.parameterTypes.length === call.args.length + offset
    );
    for (
      let index = 0;
      index < call.args.length && candidates.length;
      index += 1
    ) {
      const actual = inferType(call.args[index], catalog);
      const remaining = candidates.filter(
        (fn) =>
          fn.variadic ||
          accepts(fn.parameterTypes[index + offset], actual, catalog)
      );
      if (!remaining.length && actual) {
        const expected = [
          ...new Set(candidates.map((fn) => fn.parameterTypes[index + offset]))
        ]
          .sort()
          .join(" or ");
        return {
          message: `${call.name} argument ${index + 1}: expected ${expected}, but this expression produces ${actual.dimension ? dimensionLabel(actual.dimension) : actual.name}.`,
          from: call.args[index].from,
          to: call.args[index].to
        };
      }
      candidates = remaining;
    }
  }
  for (const child of children(root)) {
    const nested = diagnostic(child, catalog);
    if (nested) return nested;
  }
  return undefined;
}

/**
 * Chooses an editable constructor argument default.
 * @param name - Parameter name, if known.
 * @param type - Parameter type.
 * @returns A valid default expression.
 */
function defaultArgument(name: string, type: string): string {
  if (name === "vertexCount") return "6";
  if (name === "cos") return "1";
  if (name === "sin") return "0";
  if (type === "Length")
    return ["width", "height", "radius", "xSemiAxis", "ySemiAxis"].includes(
      name
    )
      ? "1 m"
      : "0 m";
  if (type === "Angle") return "0 rad";
  if (type === "Rotation") return "Rotation(0 rad)";
  if (type === "Translation")
    return name === "oppositeCorner"
      ? "Translation(1 m, 1 m)"
      : "Translation(0 m, 0 m)";
  if (type === "Pose") return "Pose()";
  if (type === "Rectangle") return "Rectangle(1 m, 1 m)";
  if (type === "Quantity") return "0";
  return name === "radius" ? "1" : "0";
}

const preferred: Record<string, string[]> = {
  Pose: ["x", "y", "heading"],
  Transform: ["x", "y", "heading"],
  Twist: ["dx", "dy", "dtheta"],
  Translation: ["x", "y"],
  Rotation: ["angle"],
  Rectangle: ["x", "y", "width", "height"],
  Polygon: ["rectangle"],
  Ellipse: ["x", "y", "xSemiAxis", "ySemiAxis"],
  Inscribed: ["x", "y", "heading", "radius", "vertexCount"],
  Circumscribed: ["x", "y", "heading", "radius", "vertexCount"]
};

/**
 * Selects distinct geometry constructors in preferred order.
 * @param name - Constructor name.
 * @param functions - Named overloads.
 * @returns Distinct constructor overloads.
 */
function constructorOverloads(
  name: string,
  functions: ExpressionFunction[]
): ExpressionFunction[] {
  if (!preferred[name]) return [];
  const seen = new Set<string>();
  const result = [...readable(functions)]
    .sort((a, b) => Number(hasNames(b)) - Number(hasNames(a)))
    .filter((fn) => {
      const key = JSON.stringify(fn.parameterTypes);
      if (
        fn.isMethod ||
        fn.variadic ||
        (fn.returnType !== name &&
          !(
            ["Inscribed", "Circumscribed"].includes(name) &&
            fn.returnType === "Polygon"
          )) ||
        seen.has(key)
      )
        return false;
      seen.add(key);
      return true;
    });
  const poseRanks = [
    ["Length", "Length", "Angle"],
    ["Length", "Length", "Rotation"],
    ["Translation", "Rotation"],
    ["Translation", "Angle"],
    ["Length", "Length"],
    ["Angle"],
    ["Rotation"],
    ["Translation"],
    []
  ];
  const rank = (fn: ExpressionFunction): number => {
    if (name === "Pose" || name === "Transform") {
      const index = poseRanks.findIndex(
        (types) => JSON.stringify(types) === JSON.stringify(fn.parameterTypes)
      );
      return index < 0 ? 9 : index;
    }
    if (JSON.stringify(fn.parameterNames) === JSON.stringify(preferred[name]))
      return 0;
    return fn.parameterTypes.length === 0 ? 2 : 1;
  };
  return result.sort((left, right) => rank(left) - rank(right));
}

/**
 * Builds a constructor edit with argument tab stops.
 * @param name - Constructor name.
 * @param fn - Selected overload.
 * @param start - UTF-16 replacement start.
 * @param end - UTF-16 replacement end.
 * @param includeTypes - Whether types are needed to distinguish labels.
 * @returns Completion item and editable defaults.
 */
function constructorItem(
  name: string,
  fn: ExpressionFunction,
  start: number,
  end: number,
  includeTypes: boolean
): CompletionItem {
  const args = fn.parameterTypes.map((type, index) =>
    defaultArgument(hasNames(fn) ? fn.parameterNames[index] : "", type)
  );
  const labels = fn.parameterTypes.map((type, index) =>
    hasNames(fn)
      ? `${fn.parameterNames[index]}${includeTypes ? `: ${type}` : ""}`
      : type
  );
  const text = `${name}(${args.join(", ")})`;
  let position = name.length + 1;
  const tabstops = args.map((arg, index) => {
    const stop = {
      index: index + 1,
      start: position,
      end: position + arg.length
    };
    position += arg.length + 2;
    return stop;
  });
  return {
    label: `${name}(${labels.join(", ")})`,
    kind: "Constructor",
    detail: fn.returnType,
    signatures: [signature(fn, 0).label],
    edit: {
      start,
      end,
      text,
      cursor: start + text.length,
      ...(tabstops.length ? { tabstops } : {})
    }
  };
}

/**
 * Finds unambiguous parameter names for calls, including temporarily empty
 * arguments and unfinished member accesses.
 * @param expression - Expression text.
 * @param catalog - Host-provided declarations and overloads.
 * @returns Parameter hints in source order.
 */
export function expressionInlayHints(
  expression: string,
  catalog: ExpressionCatalog
): ExpressionInlayHint[] {
  let root: Expression;
  let insertedAt: number | undefined;
  let marker = "__choreo_missing_argument";
  try {
    root = parseExpression(expression, (name) =>
      Object.hasOwn(catalog.units, name)
    );
  } catch (error) {
    if (!(error instanceof ExpressionSyntaxError)) throw error;
    const position = error.offset;
    const missingArgument =
      error.message === "Expected expression" &&
      [",", ")"].includes(expression[position]) &&
      /[,(]$/.test(expression.slice(0, position).trimEnd());
    const missingMember =
      error.message === "Expected member name" &&
      (position === expression.length ||
        [",", ")", "]"].includes(expression[position]));
    if (!missingArgument && !missingMember) {
      return [];
    }
    while (
      expression.includes(marker) ||
      Object.hasOwn(catalog.variables, marker) ||
      Object.hasOwn(catalog.units, marker)
    ) {
      marker += "_";
    }
    const recovered =
      expression.slice(0, position) + marker + expression.slice(position);
    try {
      root = parseExpression(recovered, (name) =>
        Object.hasOwn(catalog.units, name)
      );
      insertedAt = position;
    } catch (recoveryError) {
      if (recoveryError instanceof ExpressionSyntaxError) return [];
      throw recoveryError;
    }
  }
  const hints: ExpressionInlayHint[] = [];
  function visit(node: Expression): void {
    const call = node.kind === "call" ? readCall(node) : undefined;
    if (call) {
      const offset = call.receiver ? 1 : 0;
      const overloads = callOverloads(call, catalog).filter(
        (fn) =>
          !fn.variadic &&
          fn.parameterTypes.length === call.args.length + offset &&
          call.args.every((arg, index) =>
            accepts(
              fn.parameterTypes[index + offset],
              inferType(arg, catalog),
              catalog
            )
          )
      );
      call.args.forEach((arg, index) => {
        const names = new Set(
          overloads.map((fn) => fn.parameterNames[index + offset] ?? "")
        );
        if (names.size === 1) {
          const label = [...names][0];
          if (label) {
            const position =
              insertedAt !== undefined && arg.from > insertedAt
                ? arg.from - marker.length
                : arg.from;
            hints.push({ position, label });
          }
        }
      });
    }
    children(node).forEach(visit);
  }
  visit(root);
  return hints.sort((left, right) => left.position - right.position);
}

/**
 * Computes completion and signature help locally from an expression catalog.
 * @param request - Expression, UTF-16 cursor, trigger, and expected type.
 * @param catalog - Host-provided declarations and overloads.
 * @returns Ranked completion edits, signature help, and static diagnostics.
 * @throws If the cursor is outside the expression or splits a surrogate pair.
 */
export function completeExpression(
  request: LocalCompletionRequest,
  catalog: ExpressionCatalog
): CompletionResult {
  const { expression, cursor } = request;
  if (
    !Number.isInteger(cursor) ||
    cursor < 0 ||
    cursor > expression.length ||
    (cursor > 0 &&
      cursor < expression.length &&
      /[\uD800-\uDBFF]/.test(expression[cursor - 1]) &&
      /[\uDC00-\uDFFF]/.test(expression[cursor]))
  ) {
    throw new RangeError("Invalid UTF-16 cursor");
  }
  const result: CompletionResult = { items: [], signatures: [] };
  const isUnit = (name: string) => Object.hasOwn(catalog.units, name);
  try {
    const original = parseExpression(expression, isUnit);
    const mismatch = diagnostic(original, catalog);
    if (mismatch) {
      result.argumentDiagnostic = mismatch.message;
      result.argumentDiagnosticRange = { from: mismatch.from, to: mismatch.to };
    }
  } catch (error) {
    if (!(error instanceof ExpressionSyntaxError)) throw error;
    result.syntaxDiagnostic = error.message;
    result.syntaxDiagnosticOffset = error.offset;
    result.syntaxDiagnosticEndOffset = error.endOffset;
    result.syntaxDiagnosticKind = error.kind;
  }
  if (inString(expression.slice(0, cursor))) return result;
  const token = tokenRange(expression, cursor);
  let marker = "__choreo_completion_cursor";
  while (expression.includes(marker)) marker += "_";
  const before = expression.slice(0, token.from);
  const after = expression.slice(token.to);
  let root: Expression | undefined;
  for (const source of [before + marker + after, before + marker]) {
    try {
      root = parseExpression(source + closingDelimiters(source), isUnit);
      break;
    } catch (error) {
      if (!(error instanceof ExpressionSyntaxError)) throw error;
    }
  }
  if (!root) return result;
  const context = cursorContext(root, marker);
  if (!context) return result;
  let overloads: ExpressionFunction[] = [];
  const expected: string[] = [];
  if (context.call && context.argumentIndex !== undefined) {
    const call = context.call;
    const offset = call.receiver ? 1 : 0;
    overloads = callOverloads(call, catalog).filter((fn) => {
      if (
        !fn.variadic &&
        fn.parameterTypes.length <= context.argumentIndex! + offset
      )
        return false;
      return call.args
        .slice(0, context.argumentIndex)
        .every(
          (arg, index) =>
            fn.variadic ||
            accepts(
              fn.parameterTypes[index + offset],
              inferType(arg, catalog),
              catalog
            )
        );
    });
    result.signatures = readable(overloads).map((fn) => signature(fn, offset));
    result.activeParameter = context.argumentIndex;
    for (const fn of overloads) {
      const parameter = fn.parameterTypes[context.argumentIndex + offset];
      if (parameter) expected.push(parameter);
    }
  } else if (request.expected) expected.push(request.expected.name);

  let unitType: ExpressionType | undefined;
  for (const parameter of expected) {
    const candidate = canonical({ name: parameter }, catalog);
    if (candidate.name !== "Quantity") continue;
    if (
      !candidate.dimension ||
      (unitType?.dimension &&
        !dimensionsEqual(unitType.dimension, candidate.dimension))
    ) {
      unitType = undefined;
      break;
    }
    unitType = candidate;
  }
  if (!context.call && request.expected)
    unitType = canonical(request.expected, catalog);
  const namespace = context.member && memberPath(context.member.receiver);
  const namespacePrefix =
    namespace &&
    Object.keys(catalog.variables).some((name) =>
      name.startsWith(`${namespace}.`)
    )
      ? `${namespace}.`
      : "";
  const receiver =
    context.member && !namespacePrefix
      ? inferType(context.member.receiver, catalog)
      : undefined;
  const prefix = namespacePrefix + token.prefix;
  if (!request.manual && !token.prefix && !context.member) return result;
  const compatible = (type: ExpressionType, variable: boolean): boolean => {
    if (!context.unit || !unitType?.dimension) return true;
    const actual = canonical(type, catalog);
    return (
      (!variable || actual.name === "Quantity") &&
      (!actual.dimension ||
        dimensionsEqual(actual.dimension, unitType.dimension))
    );
  };
  const candidates = new Map<
    string,
    { type?: ExpressionType; kind: string; functions?: ExpressionFunction[] }
  >();
  if (!context.member || namespacePrefix) {
    for (const [name, type] of Object.entries(catalog.variables)) {
      if (compatible(type, true))
        candidates.set(name, { type, kind: "Variable" });
    }
  }
  if (!context.member) {
    for (const [name, type] of Object.entries(catalog.units)) {
      if (compatible(type, false) && !candidates.has(name))
        candidates.set(name, { type, kind: "Unit" });
    }
  }
  if (!namespacePrefix && !context.unit) {
    for (const fn of catalog.functions) {
      if (!/^[A-Za-z_0-9]+$/.test(fn.name)) continue;
      if (
        context.member &&
        (!receiver ||
          ["Quantity", "Boolean"].includes(receiver.name) ||
          (fn.name === fn.returnType && !fn.isMethod) ||
          !fn.parameterTypes.length ||
          !accepts(fn.parameterTypes[0], receiver, catalog))
      )
        continue;
      const current = candidates.get(fn.name);
      if (current && !current.functions && !context.member) continue;
      if (current?.functions) current.functions.push(fn);
      else
        candidates.set(fn.name, {
          kind: context.member ? "Method" : "Function",
          functions: [fn]
        });
    }
  }
  if (!request.manual && candidates.has(prefix)) return result;
  const matchesExpected = (type: ExpressionType): boolean => {
    if (context.call) {
      return expected.some((parameter) => accepts(parameter, type, catalog));
    }
    if (!request.expected) return false;
    const required = canonical(request.expected, catalog);
    const actual = canonical(type, catalog);
    return (
      required.name === actual.name &&
      (!required.dimension ||
        !actual.dimension ||
        dimensionsEqual(required.dimension, actual.dimension))
    );
  };
  const names = [...candidates.keys()].filter(
    (name) =>
      name.toLowerCase().startsWith(prefix.toLowerCase()) &&
      (name !== prefix || (request.manual && candidates.get(name)?.functions))
  );
  if (!context.member) {
    const rank = (name: string): number => {
      const candidate = candidates.get(name)!;
      if (expected.includes(name)) return 0;
      if (candidate.type && matchesExpected(candidate.type)) return 1;
      if (
        candidate.functions?.some((fn) =>
          matchesExpected({ name: fn.returnType })
        )
      )
        return 2;
      return 3;
    };
    names.sort(
      (left, right) =>
        rank(left) - rank(right) ||
        Number(right.startsWith(prefix)) - Number(left.startsWith(prefix)) ||
        left.localeCompare(right)
    );
  } else names.sort();
  const start =
    namespacePrefix && context.member
      ? context.member.receiver.from
      : token.from;
  for (const name of names) {
    const candidate = candidates.get(name)!;
    const fns = candidate.functions ?? [];
    const insertCall =
      fns.length > 0 && expression.slice(token.to).trimStart()[0] !== "(";
    const constructors =
      insertCall && !context.member ? constructorOverloads(name, fns) : [];
    if (constructors.length) {
      const label = (fn: ExpressionFunction): string =>
        fn.parameterTypes
          .map((type, i) => (hasNames(fn) ? fn.parameterNames[i] : type))
          .join(", ");
      for (const fn of constructors) {
        const duplicate =
          constructors.filter((other) => label(other) === label(fn)).length > 1;
        result.items.push(
          constructorItem(name, fn, start, token.to, duplicate)
        );
      }
      continue;
    }
    const noArgs =
      fns.length > 0 &&
      fns.every(
        (fn) =>
          !fn.variadic && fn.parameterTypes.length === (context.member ? 1 : 0)
      );
    const text = name + (insertCall ? "()" : "");
    const type = candidate.type;
    const detail = type
      ? candidate.kind === "Unit"
        ? type.dimension
          ? dimensionLabel(type.dimension)
          : type.name
        : type.name +
          (type.dimension ? `, ${dimensionLabel(type.dimension)}` : "")
      : [...new Set(fns.map((fn) => fn.returnType))].sort().join(" | ");
    result.items.push({
      label: name,
      kind:
        candidate.kind === "Function" &&
        fns.some((fn) => fn.returnType === name)
          ? "Constructor"
          : candidate.kind,
      detail,
      signatures: readable(fns).map(
        (fn) => signature(fn, context.member ? 1 : 0).label
      ),
      edit: {
        start,
        end: token.to,
        text,
        cursor: start + name.length + (insertCall ? (noArgs ? 2 : 1) : 0)
      }
    });
  }
  return result;
}
