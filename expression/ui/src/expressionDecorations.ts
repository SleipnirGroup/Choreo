import {
  ExpressionSyntaxError,
  tokenize,
  type ExpressionInlayHint
} from "@choreo/expression-language";
import { StateEffect, StateField } from "@codemirror/state";
import {
  Decoration,
  EditorView,
  ViewPlugin,
  WidgetType,
  type DecorationSet,
  type ViewUpdate
} from "@codemirror/view";

class HintWidget extends WidgetType {
  constructor(private readonly label: string) {
    super();
  }

  eq(other: HintWidget): boolean {
    return this.label === other.label;
  }

  toDOM(): HTMLElement {
    const element = document.createElement("span");
    element.className = "cm-expression-hint";
    element.dataset.label = `${this.label}:`;
    element.setAttribute("aria-hidden", "true");
    return element;
  }
}

/**
 * Creates decorations for valid argument hint positions.
 * @param hints - Parameter names and UTF-16 offsets.
 * @returns The argument hint decorations.
 */
export function inlayDecorations(hints: ExpressionInlayHint[]) {
  return Decoration.set(
    hints.map((hint) =>
      Decoration.widget({
        widget: new HintWidget(hint.label),
        side: -1
      }).range(hint.position)
    ),
    true
  );
}

export const setInlayDecorations = StateEffect.define<DecorationSet>();

export const inlayDecorationField = StateField.define<DecorationSet>({
  create: () => Decoration.none,
  update(decorations, transaction) {
    let updated = decorations.map(transaction.changes);
    for (const effect of transaction.effects) {
      if (effect.is(setInlayDecorations)) updated = effect.value;
    }
    return updated;
  },
  provide: (field) => EditorView.decorations.from(field)
});

export const setDiagnosticDecorations = StateEffect.define<DecorationSet>();

export const diagnosticDecorationField = StateField.define<DecorationSet>({
  create: () => Decoration.none,
  update(decorations, transaction) {
    let updated = decorations.map(transaction.changes);
    for (const effect of transaction.effects) {
      if (effect.is(setDiagnosticDecorations)) updated = effect.value;
    }
    return updated;
  },
  provide: (field) => EditorView.decorations.from(field)
});

/**
 * Marks a UTF-16 diagnostic range, token, or character at a diagnostic point.
 * @param source - Expression to mark.
 * @param offset - Diagnostic position in UTF-16 code units.
 * @param endOffset - Exclusive diagnostic end, when available.
 * @returns The diagnostic decoration.
 */
export function diagnosticDecorations(
  source: string,
  offset?: number,
  endOffset?: number
) {
  if (
    offset === undefined ||
    !Number.isInteger(offset) ||
    offset < 0 ||
    offset > source.length ||
    source.length === 0
  ) {
    return Decoration.none;
  }
  let from = offset === source.length ? offset - 1 : offset;
  if (from > 0 && /[\uDC00-\uDFFF]/.test(source[from])) from -= 1;
  let to = from + (source.codePointAt(from)! > 0xffff ? 2 : 1);
  if (
    endOffset !== undefined &&
    Number.isInteger(endOffset) &&
    endOffset > offset &&
    endOffset <= source.length &&
    !/[\uDC00-\uDFFF]/.test(source[endOffset] ?? "")
  ) {
    to = endOffset;
  } else if (offset < source.length) {
    let tokens;
    try {
      tokens = tokenize(source);
    } catch (error) {
      if (!(error instanceof ExpressionSyntaxError)) throw error;
      tokens = tokenize(source.slice(0, error.offset));
    }
    const token = tokens.find(
      (candidate) =>
        candidate.kind !== "end" &&
        candidate.from <= offset &&
        offset < candidate.to
    );
    if (token) {
      from = token.from;
      to = token.to;
    }
  }
  return Decoration.set([
    Decoration.mark({ class: "cm-expression-diagnostic" }).range(from, to)
  ]);
}

/**
 * Highlights the valid token prefix of the current draft.
 * @param view - CodeMirror view containing the draft.
 * @returns Syntax decorations for the parsed tokens.
 */
function syntaxDecorations(view: EditorView): DecorationSet {
  const source = view.state.doc.toString();
  let tokens;
  try {
    tokens = tokenize(source);
  } catch (error) {
    if (!(error instanceof ExpressionSyntaxError)) throw error;
    tokens = tokenize(source.slice(0, error.offset));
  }
  return Decoration.set(
    tokens.flatMap((token) => {
      let category: string | undefined;
      if (
        token.kind === "number" ||
        token.kind === "string" ||
        token.kind === "operator"
      ) {
        category = token.kind;
      } else if (token.kind === "identifier") {
        category =
          token.text === "true" || token.text === "false"
            ? "boolean"
            : /^\s*\(/.test(source.slice(token.to))
              ? "function"
              : "identifier";
      }
      return category
        ? [
            Decoration.mark({ class: `cm-expression-${category}` }).range(
              token.from,
              token.to
            )
          ]
        : [];
    }),
    true
  );
}

/** CodeMirror extension highlighting expression tokens without evaluation. */
export const expressionHighlighting = ViewPlugin.fromClass(
  class {
    decorations: DecorationSet;

    constructor(view: EditorView) {
      this.decorations = syntaxDecorations(view);
    }

    update(update: ViewUpdate): void {
      if (update.docChanged) this.decorations = syntaxDecorations(update.view);
    }
  },
  { decorations: (plugin) => plugin.decorations }
);
