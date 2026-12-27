import {
  ExpressionSyntaxError,
  parseExpression,
  type Expression
} from "./parser.ts";
import type {
  CompletionItem,
  CompletionResult,
  ScalarDimension
} from "@choreo/expression-types";
import { dimensionsEqual } from "@choreo/expression-types";
import type { ExpressionCatalog } from "./catalog.ts";
import { inferType } from "./catalog.ts";
import { completeExpression } from "./completion.ts";

/** UTF-16 source range, with an exclusive end offset. */
export interface DeclarationSpan {
  from: number;
  to: number;
}

/** A source-positioned declaration parser diagnostic. */
export interface DeclarationDiagnostic extends DeclarationSpan {
  code:
    | "expected-declaration"
    | "expected-type"
    | "invalid-unit-expression"
    | "invalid-initializer"
    | "missing-semicolon"
    | "unterminated-comment"
    | "unterminated-namespace"
    | "unterminated-string";
  message: string;
}

/** A named type or a Quantity parameterized by a unit expression. */
export type DeclarationType =
  | ({ kind: "named"; name: string } & DeclarationSpan)
  | ({
      kind: "quantity";
      name: "Quantity";
      /** Unit expression without the surrounding quotes. */
      unitExpression: string;
      unitSpan: DeclarationSpan;
    } & DeclarationSpan);

/** A syntactically eligible or rejected declaration. */
export interface TypeDeclaration extends DeclarationSpan {
  kind: "declaration";
  /** Unqualified declaration identifier. */
  name?: string;
  type?: DeclarationType;
  /** Parsed initializer expression with document-relative UTF-16 offsets. */
  initializer?: Expression;
  initializerSpan?: DeclarationSpan;
  /** Namespace path from the document root. */
  namespace: string[];
  /** True only when the complete declaration matches the grammar. */
  eligible: boolean;
  diagnostics: DeclarationDiagnostic[];
}

/** A namespace containing declarations and nested namespaces. */
export interface DeclarationNamespace extends DeclarationSpan {
  kind: "namespace";
  name: string;
  namespace: string[];
  declarations: DeclarationNode[];
}

export type DeclarationNode = TypeDeclaration | DeclarationNamespace;

/** Parsed declaration source and its syntax diagnostics. */
export interface DeclarationDocument {
  declarations: DeclarationNode[];
  diagnostics: DeclarationDiagnostic[];
}

/** Catalog hook used to distinguish unit identifiers from callable names. */
export interface DeclarationParserOptions {
  isUnit?: (name: string) => boolean;
}

/**
 * Built-in named types understood by the declaration language.
 * Other identifier names are also accepted as named types, allowing callers
 * to provide project-specific aliases without semantic analysis here.
 */
export const declarationTypeNames = [
  "Number",
  "Length",
  "LinVel",
  "LinAcc",
  "Angle",
  "AngVel",
  "AngAcc",
  "Time",
  "Mass",
  "Torque",
  "MoI",
  "Pose",
  "Translation",
  "Polygon",
  "Rotation",
  "Transform",
  "Rectangle",
  "Ellipse",
  "Current",
  "KT",
  "KV"
] as const;

type Lexeme = {
  kind: "identifier" | "string" | "punctuation" | "other" | "end";
  text: string;
  from: number;
  to: number;
  terminated?: boolean;
};

function startsDeclaration(tokens: Lexeme[], index: number): boolean {
  const token = tokens[index];
  return (
    token?.kind === "identifier" &&
    (tokens[index + 1]?.text === ":" ||
      (tokens[index + 1]?.text === "=" &&
        tokens[index - 1]?.text !== ":" &&
        tokens[index + 2]?.text !== "=") ||
      (token.text === "namespace" &&
        tokens[index + 1]?.kind === "identifier" &&
        tokens[index + 2]?.text === "{"))
  );
}

class DeclarationParseError extends Error {
  constructor(readonly diagnostic: DeclarationDiagnostic) {
    super(diagnostic.message);
  }
}

function lex(source: string): {
  tokens: Lexeme[];
  diagnostics: DeclarationDiagnostic[];
  comments: DeclarationSpan[];
} {
  const tokens: Lexeme[] = [];
  const diagnostics: DeclarationDiagnostic[] = [];
  const comments: DeclarationSpan[] = [];
  let position = 0;
  while (position < source.length) {
    const character = source[position];
    if (/\s/.test(character)) {
      position += 1;
    } else if (source.startsWith("//", position)) {
      const from = position;
      const newline = source.indexOf("\n", position + 2);
      position = newline < 0 ? source.length : newline;
      comments.push({ from, to: position });
    } else if (source.startsWith("/*", position)) {
      const from = position;
      const end = source.indexOf("*/", position + 2);
      if (end < 0) {
        diagnostics.push({
          code: "unterminated-comment",
          message: "Unterminated block comment",
          from,
          to: source.length
        });
        position = source.length;
      } else {
        position = end + 2;
      }
      comments.push({ from, to: position });
    } else {
      const from = position;
      const identifier = /^[A-Za-z_][A-Za-z_0-9]*/.exec(source.slice(position));
      if (identifier) {
        position += identifier[0].length;
        tokens.push({
          kind: "identifier",
          text: identifier[0],
          from,
          to: position
        });
      } else if (character === '"' || character === "'") {
        const quote = character;
        position += 1;
        let closed = false;
        while (position < source.length) {
          const current = source[position++];
          if (current === "\\") {
            if (position < source.length) position += 1;
          } else if (current === quote) {
            closed = true;
            break;
          }
        }
        if (!closed) {
          const boundary = source.slice(from + 1).search(/[;}]/);
          if (boundary >= 0) position = from + 1 + boundary;
        }
        tokens.push({
          kind: "string",
          text: source.slice(from, position),
          from,
          to: position,
          terminated: closed
        });
        if (!closed) {
          diagnostics.push({
            code: "unterminated-string",
            message: "Unterminated string",
            from,
            to: position
          });
        }
      } else if ("{}:;<>()[].,*+/-^=".includes(character)) {
        position += 1;
        tokens.push({
          kind: "punctuation",
          text: character,
          from,
          to: position
        });
      } else {
        position += source.codePointAt(position)! > 0xffff ? 2 : 1;
        tokens.push({
          kind: "other",
          text: source.slice(from, position),
          from,
          to: position
        });
      }
    }
  }
  tokens.push({
    kind: "end",
    text: "",
    from: source.length,
    to: source.length
  });
  return { tokens, diagnostics, comments };
}

function blankComments(text: string): string {
  const characters = text.split("");
  let position = 0;
  while (position < text.length) {
    if (text[position] === '"' || text[position] === "'") {
      const quote = text[position++];
      while (position < text.length) {
        if (text[position] === "\\") {
          position += Math.min(2, text.length - position);
        } else if (text[position++] === quote) {
          break;
        }
      }
    } else if (text.startsWith("//", position)) {
      while (
        position < text.length &&
        text[position] !== "\r" &&
        text[position] !== "\n"
      ) {
        characters[position] = " ";
        position += 1;
      }
    } else if (text.startsWith("/*", position)) {
      const start = position;
      const end = text.indexOf("*/", position + 2);
      position = end < 0 ? text.length : end + 2;
      for (let index = start; index < position; index += 1) {
        if (text[index] !== "\r" && text[index] !== "\n") {
          characters[index] = " ";
        }
      }
    } else {
      position += text.codePointAt(position)! > 0xffff ? 2 : 1;
    }
  }
  return characters.join("");
}

function shiftExpression(node: Expression, offset: number): Expression {
  const span = { from: node.from + offset, to: node.to + offset };
  switch (node.kind) {
    case "number":
    case "identifier":
    case "string":
      return { ...node, ...span };
    case "group":
      return {
        ...node,
        ...span,
        expression: shiftExpression(node.expression, offset)
      };
    case "unary":
      return {
        ...node,
        ...span,
        operand: shiftExpression(node.operand, offset)
      };
    case "binary":
    case "implicit":
      return {
        ...node,
        ...span,
        left: shiftExpression(node.left, offset),
        right: shiftExpression(node.right, offset)
      };
    case "member":
      return {
        ...node,
        ...span,
        receiver: shiftExpression(node.receiver, offset)
      };
    case "call":
      return {
        ...node,
        ...span,
        callee: shiftExpression(node.callee, offset),
        args: node.args.map((argument) => shiftExpression(argument, offset))
      };
    case "index":
      return {
        ...node,
        ...span,
        receiver: shiftExpression(node.receiver, offset),
        index: shiftExpression(node.index, offset)
      };
    case "array":
      return {
        ...node,
        ...span,
        items: node.items.map((item) => shiftExpression(item, offset))
      };
  }
}

class DeclarationParser {
  private index = 0;
  readonly diagnostics: DeclarationDiagnostic[];

  constructor(
    private readonly source: string,
    private readonly tokens: Lexeme[],
    diagnostics: DeclarationDiagnostic[],
    private readonly isUnit?: (name: string) => boolean
  ) {
    this.diagnostics = [...diagnostics];
  }

  private current(): Lexeme {
    return this.tokens[this.index];
  }

  private take(): Lexeme {
    return this.tokens[this.index++];
  }

  parse(): DeclarationNode[] {
    return this.scope([], false).declarations;
  }

  private scope(
    namespace: string[],
    nested: boolean
  ): { declarations: DeclarationNode[]; close?: Lexeme } {
    const declarations: DeclarationNode[] = [];
    while (this.current().kind !== "end") {
      if (this.current().text === ";") {
        this.take();
        continue;
      }
      if (this.current().text === "}") {
        const close = this.take();
        if (!nested) {
          this.diagnostics.push({
            code: "expected-declaration",
            message: "Unexpected closing brace",
            from: close.from,
            to: close.to
          });
          continue;
        }
        return { declarations, close };
      }
      if (
        this.current().text === "namespace" &&
        this.tokens[this.index + 1]?.kind === "identifier" &&
        this.tokens[this.index + 2]?.text === "{"
      ) {
        const start = this.take();
        const name = this.take();
        this.take();
        const path = [...namespace, name.text];
        const body = this.scope(path, true);
        const end = body.close?.to ?? this.source.length;
        if (!body.close) {
          this.diagnostics.push({
            code: "unterminated-namespace",
            message: `Unterminated namespace '${name.text}'`,
            from: start.from,
            to: end
          });
        }
        declarations.push({
          kind: "namespace",
          name: name.text,
          namespace: path,
          declarations: body.declarations,
          from: start.from,
          to: end
        });
        continue;
      }
      declarations.push(this.declaration(namespace));
    }
    return { declarations };
  }

  private declaration(namespace: string[]): TypeDeclaration {
    const startIndex = this.index;
    const start = this.current().from;
    let end = start;
    let terminated = false;
    while (this.current().kind !== "end" && this.current().text !== "}") {
      if (this.index > startIndex && startsDeclaration(this.tokens, this.index))
        break;
      const token = this.take();
      end = token.to;
      if (token.text === ";") {
        terminated = true;
        break;
      }
    }
    const segment = this.tokens.slice(
      startIndex,
      terminated ? this.index - 1 : this.index
    );
    const localDiagnostics: DeclarationDiagnostic[] = [];
    if (!terminated) {
      localDiagnostics.push({
        code: "missing-semicolon",
        message: "Expected ';' after declaration",
        from: this.current().from,
        to: this.current().to
      });
    } else {
      end = this.tokens[this.index - 1].to;
    }

    let name: string | undefined;
    let type: DeclarationType | undefined;
    let initializer: Expression | undefined;
    let initializerSpan: DeclarationSpan | undefined;
    const first = segment[0];
    if (!first || (segment.length === 0 && terminated)) {
      if (terminated) {
        localDiagnostics.push({
          code: "expected-declaration",
          message: "Expected a declaration before ';'",
          from: start,
          to: end
        });
        this.diagnostics.push(...localDiagnostics);
      }
      return {
        kind: "declaration",
        namespace,
        from: start,
        to: end,
        eligible: false,
        diagnostics: localDiagnostics
      };
    }
    if (first.kind !== "identifier") {
      localDiagnostics.push({
        code: "expected-declaration",
        message: "Expected a declaration in the form 'name = expression;'",
        from: first.from,
        to: segment[1]?.to ?? first.to
      });
    } else {
      name = first.text;
      try {
        const colon = segment[1];
        let equalsIndex = 1;
        if (colon?.text === ":") {
          type = this.parseType(segment, 2);
          equalsIndex = this.typeEndIndex;
        }
        const equals = segment[equalsIndex];
        if (equals?.text !== "=") {
          localDiagnostics.push({
            code: "expected-declaration",
            message: type
              ? "Expected '=' after declaration type"
              : "Expected ':' or '=' after declaration name",
            from: equals?.from ?? type?.to ?? first.to,
            to: equals?.to ?? type?.to ?? first.to
          });
        } else {
          const firstInitializer = segment[equalsIndex + 1];
          const lastInitializer = segment[segment.length - 1];
          if (!firstInitializer) {
            localDiagnostics.push({
              code: "invalid-initializer",
              message: "Expected an initializer expression after '='",
              from: equals.to,
              to: equals.to
            });
          } else {
            initializerSpan = {
              from: firstInitializer.from,
              to: lastInitializer.to
            };
            try {
              initializer = shiftExpression(
                parseExpression(
                  blankComments(
                    this.source.slice(initializerSpan.from, initializerSpan.to)
                  ),
                  this.isUnit ?? (() => false)
                ),
                initializerSpan.from
              );
            } catch (error) {
              if (error instanceof ExpressionSyntaxError) {
                localDiagnostics.push({
                  code: "invalid-initializer",
                  message: error.message,
                  from: initializerSpan.from + error.offset,
                  to: initializerSpan.from + (error.endOffset ?? error.offset)
                });
              } else {
                throw error;
              }
            }
          }
        }
      } catch (error) {
        if (!(error instanceof DeclarationParseError)) throw error;
        localDiagnostics.push(error.diagnostic);
      }
    }
    this.diagnostics.push(...localDiagnostics);
    return {
      kind: "declaration",
      name,
      type,
      initializer,
      initializerSpan,
      namespace,
      from: start,
      to: end,
      eligible: localDiagnostics.length === 0 && Boolean(name && initializer),
      diagnostics: localDiagnostics
    };
  }

  private typeEndIndex = 0;

  private parseType(
    segment: Lexeme[],
    at: number
  ): DeclarationType | undefined {
    const token = segment[at];
    if (!token || token.kind !== "identifier") {
      throw new DeclarationParseError({
        code: "expected-type",
        message: "Expected a type name",
        from: token?.from ?? segment[segment.length - 1].to,
        to: token?.to ?? segment[segment.length - 1].to
      });
    }
    if (token.text !== "Quantity") {
      this.typeEndIndex = at + 1;
      return {
        kind: "named",
        name: token.text,
        from: token.from,
        to: token.to
      };
    }
    const open = segment[at + 1];
    const unit = segment[at + 2];
    const close = segment[at + 3];
    if (
      open?.text !== "(" ||
      unit?.kind !== "string" ||
      !unit.terminated ||
      !unit.text.startsWith('"') ||
      unit.text.length < 2 ||
      !unit.text.endsWith('"') ||
      close?.text !== ")"
    ) {
      throw new DeclarationParseError({
        code: "expected-type",
        message: "Expected 'Quantity(\"unit expression\")'",
        from: token.from,
        to: segment[segment.length - 1].to
      });
    }
    const unitSpan = { from: unit.from + 1, to: unit.to - 1 };
    const unitExpression = this.source.slice(unitSpan.from, unitSpan.to);
    if (!unitExpression.trim()) {
      throw new DeclarationParseError({
        code: "invalid-unit-expression",
        message: "Expected a unit expression inside Quantity",
        from: unitSpan.from,
        to: unitSpan.to
      });
    }
    this.typeEndIndex = at + 4;
    return {
      kind: "quantity",
      name: "Quantity",
      unitExpression,
      unitSpan,
      from: token.from,
      to: close.to
    };
  }
}

/**
 * Parses a declaration document. Grammar: `name[: Type] = expression;`, where
 * `Type` is an identifier or `Quantity("unit expression")`. Namespaces use
 * `namespace name { declarations }`. Comments use the line or block form.
 * Invalid declarations recover at the next semicolon or namespace close.
 *
 * The initializer uses the expression parser; comments are masked while
 * preserving source offsets. `isUnit` supplies its unit-name predicate.
 * Quantity unit text is opaque here and is validated by the native evaluator.
 * No expression is evaluated.
 * @param source - Declaration source text.
 * @param options - Optional catalog hooks for expression parsing.
 * @returns Source-positioned declarations and diagnostics.
 */
export function parseDeclarationDocument(
  source: string,
  options: DeclarationParserOptions = {}
): DeclarationDocument {
  const { tokens, diagnostics } = lex(source);
  const parser = new DeclarationParser(
    source,
    tokens,
    diagnostics,
    options.isUnit
  );
  const declarations = parser.parse();
  return { declarations, diagnostics: parser.diagnostics };
}

const dimensionTypes: [string, ScalarDimension][] = [
  ["Number", {}],
  ["Length", { meter: 1 }],
  ["LinVel", { meter: 1, second: -1 }],
  ["LinAcc", { meter: 1, second: -2 }],
  ["Angle", { radian: 1 }],
  ["AngVel", { radian: 1, second: -1 }],
  ["AngAcc", { radian: 1, second: -2 }],
  ["Time", { second: 1 }],
  ["Mass", { kilogram: 1 }],
  ["Torque", { kilogram: 1, meter: 2, second: -2 }],
  ["MoI", { kilogram: 1, meter: 2 }],
  ["Current", { ampere: 1 }],
  ["KT", { kilogram: 1, meter: 2, second: -2, ampere: -1 }],
  ["KV", { kilogram: 1, meter: 2, second: -2, ampere: -1, radian: -1 }]
];

/** Returns hints from the catalog for this exact published document. */
export function declarationTypeInlayHints(
  source: string,
  catalog: ExpressionCatalog
): { position: number; label: string }[] {
  const parsed = parseDeclarationDocument(source, {
    isUnit: (name) => Object.hasOwn(catalog.units, name)
  });
  const hints: { position: number; label: string }[] = [];
  const visit = (nodes: DeclarationNode[]) => {
    for (const node of nodes) {
      if (node.kind === "namespace") {
        visit(node.declarations);
      } else if (node.eligible && node.name && !node.type) {
        const path = [...node.namespace, node.name].join(".");
        const type = Object.hasOwn(catalog.variables, path)
          ? catalog.variables[path]
          : undefined;
        if (!type) continue;
        let label = type.name;
        if (type.name === "Quantity" && type.dimension) {
          const inferredDimension = type.dimension;
          const known = dimensionTypes.find(([, dimension]) =>
            dimensionsEqual(dimension, inferredDimension)
          );
          if (known) {
            label = known[0];
          } else {
            const units: Record<string, string> = {
              meter: "m",
              kilogram: "kg",
              second: "s",
              ampere: "A",
              kelvin: "K",
              mole: "mol",
              candela: "cd",
              radian: "rad"
            };
            const dimension = Object.entries(inferredDimension)
              .filter(([, exponent]) => exponent !== 0)
              .map(
                ([unit, exponent]) =>
                  `${units[unit] ?? unit}${exponent === 1 ? "" : `^${exponent}`}`
              )
              .join("*");
            label = `Quantity("${dimension}")`;
          }
        }
        hints.push({ position: node.from + node.name.length, label });
      }
    }
  };
  visit(parsed.declarations);
  return hints;
}

/** A completion request with UTF-16 offsets into a declaration document. */
export interface DeclarationCompletionRequest {
  source: string;
  cursor: number;
  manual: boolean;
}

/**
 * Completes declaration types, quantity units and initializer expressions.
 * The catalog represents the last published context. Variable references use
 * their full paths from the document root.
 */
export function completeDeclarationDocument(
  { source, cursor, manual }: DeclarationCompletionRequest,
  catalog: ExpressionCatalog
): CompletionResult {
  if (
    !Number.isInteger(cursor) ||
    cursor < 0 ||
    cursor > source.length ||
    (cursor > 0 &&
      cursor < source.length &&
      /[\uD800-\uDBFF]/.test(source[cursor - 1]) &&
      /[\uDC00-\uDFFF]/.test(source[cursor]))
  ) {
    throw new RangeError("Invalid UTF-16 cursor");
  }
  const empty: CompletionResult = { items: [], signatures: [] };
  const { tokens, comments } = lex(source);
  if (
    comments.some(
      ({ from, to }) =>
        cursor > from &&
        (cursor < to || (cursor === to && source.startsWith("//", from)))
    )
  ) {
    return empty;
  }

  let segmentStart = 0;
  const namespace: string[] = [];
  for (let index = 0; index < tokens.length; index += 1) {
    const token = tokens[index];
    if (token.from >= cursor) break;
    if (
      token.text === "namespace" &&
      tokens[index + 1]?.kind === "identifier" &&
      tokens[index + 2]?.text === "{" &&
      tokens[index + 2].to <= cursor
    ) {
      namespace.push(tokens[index + 1].text);
      segmentStart = tokens[index + 2].to;
      index += 2;
    } else if (startsDeclaration(tokens, index)) {
      segmentStart = token.from;
    } else if (token.text === ";" && token.to <= cursor) {
      segmentStart = token.to;
    } else if (token.text === "}" && token.to <= cursor) {
      namespace.pop();
      segmentStart = token.to;
    }
  }
  const segment = tokens.filter(
    (token) => token.kind !== "end" && token.from >= segmentStart
  );
  const endToken = segment.find(
    (token) =>
      token.from >= cursor && (token.text === ";" || token.text === "}")
  );
  const segmentEnd = endToken?.from ?? source.length;
  const relevant = segment.filter((token) => token.from < segmentEnd);
  const first = relevant[0];
  const equals = relevant.find((token) => token.text === "=");
  const typeToken =
    first?.kind === "identifier" && relevant[1]?.text === ":"
      ? relevant[2]
      : undefined;
  const unitString =
    typeToken?.text === "Quantity" &&
    relevant[3]?.text === "(" &&
    relevant[4]?.kind === "string" &&
    relevant[4].text.startsWith('"')
      ? relevant[4]
      : undefined;
  if (
    unitString &&
    cursor >= unitString.from + 1 &&
    cursor <= unitString.to - (unitString.terminated ? 1 : 0)
  ) {
    const start = unitString.from + 1;
    const end = unitString.to - (unitString.terminated ? 1 : 0);
    return shiftCompletion(
      completeExpression(
        {
          expression: source.slice(start, end),
          cursor: cursor - start,
          manual
        },
        { ...catalog, variables: {}, functions: [] }
      ),
      start
    );
  }
  if (
    tokens.some(
      (token) =>
        token.kind === "string" && cursor > token.from && cursor < token.to
    )
  ) {
    return empty;
  }
  const owners = new Map<string, TypeDeclaration>();
  const collect = (nodes: DeclarationNode[]) => {
    for (const node of nodes) {
      if (node.kind === "namespace") collect(node.declarations);
      else if (node.name) {
        const name = [...node.namespace, node.name].join(".");
        if (!owners.has(name)) owners.set(name, node);
      }
    }
  };
  collect(parseDeclarationDocument(source).declarations);
  const candidateIndex = tokens.findIndex(
    (token) =>
      token.kind === "identifier" && token.from < cursor && cursor <= token.to
  );
  const candidate = tokens[candidateIndex];
  const next = tokens[candidateIndex + 1];
  const known =
    candidate &&
    (candidate.text === "namespace" ||
      candidate.text === "true" ||
      candidate.text === "false" ||
      Object.hasOwn(catalog.units, candidate.text) ||
      Object.hasOwn(catalog.types, candidate.text) ||
      Object.hasOwn(catalog.variables, candidate.text) ||
      Object.hasOwn(
        catalog.variables,
        [...namespace, candidate.text].join(".")
      ) ||
      catalog.functions.some((fn) => fn.name === candidate.text) ||
      [...owners.entries()].some(
        ([name, declaration]) =>
          declaration.from !== candidate.from &&
          (name === candidate.text ||
            name === [...namespace, candidate.text].join("."))
      ));
  const eligibleName =
    candidate &&
    !known &&
    next?.text !== ":" &&
    next?.text !== ";" &&
    (!next ||
      next.kind === "end" ||
      next.text === "}" ||
      startsDeclaration(tokens, candidateIndex + 1));
  let canDeclare = eligibleName && !equals && candidate === first;
  if (eligibleName && candidate && equals && candidate.from > equals.to) {
    const previous = tokens[candidateIndex - 1];
    if (previous && /[\r\n]/.test(source.slice(previous.to, candidate.from))) {
      try {
        parseExpression(
          blankComments(source.slice(equals.to, candidate.from)),
          (name) => Object.hasOwn(catalog.units, name)
        );
        canDeclare = true;
      } catch (error) {
        if (!(error instanceof ExpressionSyntaxError)) throw error;
      }
    }
  }
  let snippet: CompletionItem | undefined;
  if (canDeclare && candidate) {
    const text = `${candidate.text}: Number = 0;`;
    const typeStart = candidate.text.length + 2;
    const valueStart = typeStart + "Number = ".length;
    snippet = {
      label: text,
      kind: "Snippet",
      detail: "Variable declaration",
      signatures: [],
      edit: {
        start: candidate.from,
        end: candidate.to,
        text,
        cursor: candidate.from + text.length,
        tabstops: [
          { index: 1, start: typeStart, end: typeStart + "Number".length },
          { index: 2, start: valueStart, end: valueStart + 1 }
        ]
      }
    };
  }
  if (equals && cursor >= equals.to) {
    const start = equals.to;
    const variables = { ...catalog.variables };
    for (const name of owners.keys()) delete variables[name];
    for (const [name, declaration] of owners) {
      if (declaration.from < (first?.from ?? cursor) && declaration.eligible) {
        const type = declaration.type;
        if (!type && declaration.initializer) {
          const inferred = inferType(declaration.initializer, {
            ...catalog,
            variables
          });
          if (inferred) variables[name] = inferred;
        } else if (type?.kind === "quantity") {
          variables[name] = { name: "Quantity" };
        } else if (type && Object.hasOwn(catalog.types, type.name)) {
          variables[name] = catalog.types[type.name];
        } else if (
          type &&
          declarationTypeNames.some((name) => name === type.name)
        ) {
          variables[name] = { name: type.name };
        }
      }
    }
    const type =
      typeToken && Object.hasOwn(catalog.types, typeToken.text)
        ? catalog.types[typeToken.text]
        : typeToken &&
            declarationTypeNames.some((name) => name === typeToken.text)
          ? { name: typeToken.text }
          : undefined;
    const result = shiftCompletion(
      completeExpression(
        {
          expression: blankComments(source.slice(start, segmentEnd)),
          cursor: cursor - start,
          manual,
          ...(type ? { expected: type } : {})
        },
        { ...catalog, variables }
      ),
      start
    );
    return snippet ? { ...result, items: [snippet, ...result.items] } : result;
  }
  const colon = relevant[1]?.text === ":" ? relevant[1] : undefined;
  if (colon && cursor < colon.to) return empty;
  if (!colon && first && (first.kind !== "identifier" || cursor > first.to))
    return empty;
  if (colon && typeToken && cursor > typeToken.to) return empty;
  const active = colon ? typeToken : first;
  const from = active && active.from <= cursor ? active.from : cursor;
  const to = active && active.from <= cursor ? active.to : cursor;
  const prefix = source.slice(from, cursor);
  if (!manual && !prefix) return empty;
  const items: CompletionItem[] = [
    ...(colon ? [...declarationTypeNames, "Quantity"] : ["namespace"])
  ]
    .filter(
      (name) =>
        name.toLowerCase().startsWith(prefix.toLowerCase()) && name !== prefix
    )
    .map((name) => ({
      label: name,
      kind: name === "namespace" ? "Keyword" : "Type",
      detail: name === "namespace" ? "Namespace" : "Declaration type",
      signatures: [],
      edit: { start: from, end: to, text: name, cursor: from + name.length }
    }));
  return { ...empty, items: snippet ? [snippet, ...items] : items };
}

function shiftCompletion(
  result: CompletionResult,
  offset: number
): CompletionResult {
  return {
    ...result,
    items: result.items.map((item) => ({
      ...item,
      edit: {
        ...item.edit,
        start: item.edit.start + offset,
        end: item.edit.end + offset,
        cursor: item.edit.cursor + offset
      }
    })),
    ...(result.argumentDiagnosticRange
      ? {
          argumentDiagnosticRange: {
            from: result.argumentDiagnosticRange.from + offset,
            to: result.argumentDiagnosticRange.to + offset
          }
        }
      : {}),
    ...(result.syntaxDiagnosticOffset === undefined
      ? {}
      : { syntaxDiagnosticOffset: result.syntaxDiagnosticOffset + offset }),
    ...(result.syntaxDiagnosticEndOffset === undefined
      ? {}
      : {
          syntaxDiagnosticEndOffset: result.syntaxDiagnosticEndOffset + offset
        })
  };
}
