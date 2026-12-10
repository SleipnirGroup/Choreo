/** A token and its UTF-16 source range. */
export interface Token {
  /** Token category. */
  kind: "number" | "identifier" | "string" | "operator" | "punctuation" | "end";
  /** Original source text. */
  text: string;
  /** Inclusive UTF-16 start offset. */
  from: number;
  /** Exclusive UTF-16 end offset. */
  to: number;
}

/** Expression syntax node with UTF-16 source offsets. */
export type Expression =
  | {
      kind: "number" | "identifier" | "string";
      from: number;
      to: number;
      text: string;
    }
  | { kind: "group"; from: number; to: number; expression: Expression }
  | {
      kind: "unary";
      from: number;
      to: number;
      operator: string;
      operand: Expression;
    }
  | {
      kind: "binary" | "implicit";
      from: number;
      to: number;
      operator: string;
      left: Expression;
      right: Expression;
    }
  | {
      kind: "member";
      from: number;
      to: number;
      receiver: Expression;
      name: string;
    }
  | {
      kind: "call";
      from: number;
      to: number;
      callee: Expression;
      args: Expression[];
    }
  | {
      kind: "index";
      from: number;
      to: number;
      receiver: Expression;
      index: Expression;
    }
  | { kind: "array"; from: number; to: number; items: Expression[] };

/** Syntax error with UTF-16 source positions. */
export class ExpressionSyntaxError extends Error {
  /**
   * Creates a source-positioned syntax error.
   * @param message - Diagnostic message.
   * @param offset - UTF-16 offset in the source.
   * @param endOffset - Exclusive UTF-16 end of the offending text, when known.
   * @param kind - Specific syntax error category, when known.
   */
  constructor(
    message: string,
    readonly offset: number,
    readonly endOffset?: number,
    readonly kind?: "unterminated-string"
  ) {
    super(message);
    this.name = "ExpressionSyntaxError";
  }
}

/**
 * Splits expression text into tokens without discarding source offsets.
 * @param source - Expression text.
 * @returns Tokens followed by an end marker.
 * @throws If a character or quoted string is invalid.
 */
export function tokenize(source: string): Token[] {
  const tokens: Token[] = [];
  let position = 0;
  while (position < source.length) {
    if (/\s/.test(source[position])) {
      position += 1;
      continue;
    }
    const from = position;
    const rest = source.slice(position);
    const number = /^(?:\d+\.\d+|\.\d+|\d+)(?:[eE][+-]?\d+)?/.exec(rest);
    const identifier = /^[A-Za-z_][A-Za-z_0-9]*/.exec(rest);
    if (number) {
      position += number[0].length;
      tokens.push({ kind: "number", text: number[0], from, to: position });
    } else if (identifier) {
      position += identifier[0].length;
      tokens.push({
        kind: "identifier",
        text: identifier[0],
        from,
        to: position
      });
    } else if (source[position] === '"' || source[position] === "'") {
      const quote = source[position++];
      let closed = false;
      while (position < source.length) {
        const character = source[position++];
        if (character === "\\") {
          if (position < source.length) {
            position += 1;
          }
        } else if (character === quote) {
          closed = true;
          break;
        }
      }
      if (!closed) {
        throw new ExpressionSyntaxError(
          "Unterminated string",
          from,
          position,
          "unterminated-string"
        );
      }
      tokens.push({
        kind: "string",
        text: source.slice(from, position),
        from,
        to: position
      });
    } else {
      const operator = /^(?:\|\||&&|==|!=|<=|>=|::|\+\+|--|[+\-*/%^!<>=])/.exec(
        rest
      );
      if (operator) {
        position += operator[0].length;
        tokens.push({
          kind: "operator",
          text: operator[0],
          from,
          to: position
        });
      } else if ("()[],.".includes(source[position])) {
        position += 1;
        tokens.push({
          kind: "punctuation",
          text: source.slice(from, position),
          from,
          to: position
        });
      } else {
        throw new ExpressionSyntaxError(
          "Unexpected character",
          from,
          from + (source.codePointAt(from)! > 0xffff ? 2 : 1)
        );
      }
    }
  }
  tokens.push({ kind: "end", text: "", from: position, to: position });
  return tokens;
}

const precedence: Record<string, number> = {
  "||": 1,
  "&&": 2,
  "==": 3,
  "!=": 3,
  "<": 4,
  "<=": 4,
  ">": 4,
  ">=": 4,
  "+": 5,
  "-": 5,
  "*": 6,
  "/": 6,
  "%": 6
};

class Parser {
  private index = 0;

  /**
   * Creates a parser for tokenized expression text.
   * @param tokens - Tokens including the end marker.
   * @param isUnit - Identifies names parsed as units rather than calls.
   */
  constructor(
    private readonly tokens: Token[],
    private readonly isUnit: (name: string) => boolean
  ) {}

  /** @returns The next token without consuming it. */
  private current(): Token {
    return this.tokens[this.index];
  }

  /** @returns The next token and advances the parser. */
  private take(): Token {
    return this.tokens[this.index++];
  }

  /**
   * Consumes a required punctuation token.
   * @param text - Required token text.
   * @returns The consumed token.
   * @throws If the token is missing.
   */
  private expect(text: string): Token {
    if (this.current().text !== text) {
      throw new ExpressionSyntaxError(
        `Expected '${text}'`,
        this.current().from,
        this.current().to
      );
    }
    return this.take();
  }

  /** @returns The complete expression tree. */
  parse(): Expression {
    const result = this.binary(1);
    if (this.current().kind !== "end") {
      throw new ExpressionSyntaxError(
        "Unexpected token",
        this.current().from,
        this.current().to
      );
    }
    return result;
  }

  /**
   * Parses left-associative binary operators at or above a precedence.
   * @param minimum - Minimum precedence.
   * @returns The parsed expression.
   */
  private binary(minimum: number): Expression {
    let left = this.product();
    while ((precedence[this.current().text] ?? 0) >= minimum) {
      const operator = this.take().text;
      const right = this.binary(precedence[operator] + 1);
      left = {
        kind: "binary",
        from: left.from,
        to: right.to,
        operator,
        left,
        right
      };
    }
    return left;
  }

  /** @returns An implicit multiplication expression or its first operand. */
  private product(): Expression {
    let left = this.unary();
    let last = left;
    for (;;) {
      const next = this.current();
      const allowNumber =
        last.kind !== "number" &&
        last.kind !== "string" &&
        last.kind !== "unary" &&
        !(last.kind === "binary" && last.operator === "^");
      if (
        next.kind !== "identifier" &&
        next.text !== "(" &&
        !(allowNumber && next.kind === "number")
      ) {
        return left;
      }
      const right = this.unary();
      left = {
        kind: "implicit",
        from: left.from,
        to: right.to,
        operator: "*",
        left,
        right
      };
      last = right;
    }
  }

  /** @returns A unary, power, or postfix expression. */
  private unary(): Expression {
    const current = this.current();
    if (["+", "-", "!", "++", "--"].includes(current.text)) {
      this.take();
      const operand = this.unary();
      return {
        kind: "unary",
        from: current.from,
        to: operand.to,
        operator: current.text,
        operand
      };
    }
    const left = this.postfix();
    if (this.current().text === "^") {
      this.take();
      const right = this.unary();
      return {
        kind: "binary",
        from: left.from,
        to: right.to,
        operator: "^",
        left,
        right
      };
    }
    return left;
  }

  /** @returns A primary expression and its postfix operations. */
  private postfix(): Expression {
    const token = this.take();
    let value: Expression;
    let callable = false;
    if (
      token.kind === "number" ||
      token.kind === "identifier" ||
      token.kind === "string"
    ) {
      value = {
        kind: token.kind,
        from: token.from,
        to: token.to,
        text: token.text
      };
      callable = token.kind === "identifier" && !this.isUnit(token.text);
    } else if (token.text === "(") {
      const expression = this.binary(1);
      const end = this.expect(")");
      value = { kind: "group", from: token.from, to: end.to, expression };
    } else if (token.text === "[") {
      const items = this.arguments("]");
      value = {
        kind: "array",
        from: token.from,
        to: this.tokens[this.index - 1].to,
        items
      };
    } else {
      throw new ExpressionSyntaxError(
        "Expected expression",
        token.from,
        token.to
      );
    }
    for (;;) {
      if (this.current().text === "(" && callable) {
        this.take();
        const args = this.arguments(")");
        value = {
          kind: "call",
          from: value.from,
          to: this.tokens[this.index - 1].to,
          callee: value,
          args
        };
        callable = false;
      } else if (this.current().text === "[") {
        this.take();
        const index = this.binary(1);
        const end = this.expect("]");
        value = {
          kind: "index",
          from: value.from,
          to: end.to,
          receiver: value,
          index
        };
        callable = true;
      } else if (this.current().text === "." || this.current().text === "::") {
        this.take();
        const name = this.take();
        if (name.kind !== "identifier") {
          throw new ExpressionSyntaxError(
            "Expected member name",
            name.from,
            name.to
          );
        }
        value = {
          kind: "member",
          from: value.from,
          to: name.to,
          receiver: value,
          name: name.text
        };
        callable = true;
      } else {
        return value;
      }
    }
  }

  /**
   * Parses comma-separated expressions through a closing delimiter.
   * @param close - Required closing delimiter.
   * @returns The parsed arguments.
   */
  private arguments(close: string): Expression[] {
    const args: Expression[] = [];
    if (this.current().text !== close) {
      for (;;) {
        args.push(this.binary(1));
        if (this.current().text !== ",") {
          break;
        }
        this.take();
      }
    }
    this.expect(close);
    return args;
  }
}

/**
 * Parses the expression-mode subset of ChaiScript into a source-positioned tree.
 * @param source - Expression text.
 * @param isUnit - Identifies unit names that are not callable functions.
 * @returns The parsed expression.
 * @throws If the expression is incomplete or invalid.
 */
export function parseExpression(
  source: string,
  isUnit: (name: string) => boolean = () => false
): Expression {
  return new Parser(tokenize(source), isUnit).parse();
}
