import { useId, useLayoutEffect, useRef, useState } from "react";
import {
  acceptCompletion,
  autocompletion,
  closeCompletion,
  completionStatus,
  pickedCompletion,
  startCompletion,
  type Completion
} from "@codemirror/autocomplete";
import { defaultKeymap, history, historyKeymap } from "@codemirror/commands";
import {
  Annotation,
  Compartment,
  EditorState,
  StateEffect,
  StateField,
  Transaction
} from "@codemirror/state";
import {
  Decoration,
  EditorView,
  keymap,
  type DecorationSet
} from "@codemirror/view";
import type { DeclarationCompletionRequest } from "@choreo/expression-language";
import type { CompletionResult } from "./types";
import {
  adjustSnippetForEdit,
  nextSnippetStop,
  type SnippetSession
} from "./expressionSnippet";
import expressionStyles from "./ExpressionInput.module.css";
import styles from "./VariablesDocumentEditor.module.css";

/** Supplies document completion edits with UTF-16 offsets. */
export interface VariableDocumentCompletionProvider {
  complete(
    request: DeclarationCompletionRequest,
    signal: AbortSignal
  ): Promise<CompletionResult>;
}

/** A diagnostic range is measured in UTF-16 code units, with an exclusive end. */
export interface VariablesDocumentDiagnostic {
  message: string;
  from: number;
  to: number;
}

export interface VariablesDocumentEditorProps {
  /** Accessible name of the editor. */
  ariaLabel: string;
  /** Controlled document source. Update this in response to onDraftChange. */
  value: string;
  /** Reports the complete source after an edit, including invalid or empty drafts. */
  onDraftChange: (source: string) => void;
  /** Requests that the host apply the exact current source. */
  onApply: (source: string) => void;
  /** Diagnostics and the exact source for which their ranges were computed. */
  diagnostics?: {
    source: string;
    items: readonly VariablesDocumentDiagnostic[];
  };
  /** Optional, stable completion provider for the current context. */
  completionProvider?: VariableDocumentCompletionProvider;
  /** Whether the document can be edited and applied. Defaults to true. */
  enabled?: boolean;
  /** Additional class on the editable element. */
  inputClassName?: string;
}

const externalUpdate = Annotation.define<boolean>();
type Diagnostics = NonNullable<VariablesDocumentEditorProps["diagnostics"]>;
const setDiagnostics = StateEffect.define<Diagnostics | undefined>();

function decorations(source: string, diagnostics?: Diagnostics): DecorationSet {
  if (!diagnostics || diagnostics.source !== source) return Decoration.none;
  return Decoration.set(
    diagnostics.items.flatMap(({ from, to }) => {
      if (
        !Number.isInteger(from) ||
        !Number.isInteger(to) ||
        from < 0 ||
        to < from ||
        to > source.length ||
        from === to
      )
        return [];
      return [
        Decoration.mark({ class: "cm-variable-diagnostic" }).range(from, to)
      ];
    }),
    true
  );
}

const diagnosticField = StateField.define<{
  diagnostics?: Diagnostics;
  decorations: DecorationSet;
}>({
  create: () => ({ decorations: Decoration.none }),
  update(value, transaction) {
    let diagnostics = value.diagnostics;
    for (const effect of transaction.effects) {
      if (effect.is(setDiagnostics)) diagnostics = effect.value;
    }
    return {
      diagnostics,
      decorations: decorations(transaction.newDoc.toString(), diagnostics)
    };
  },
  provide: (field) =>
    EditorView.decorations.from(field, (value) => value.decorations)
});

/**
 * Multiline source editor. The host owns parsing, diagnostics and applying changes.
 * Enter inserts a newline; Ctrl/Meta+Enter requests an apply without validating.
 */
export default function VariablesDocumentEditor({
  ariaLabel,
  value,
  onDraftChange,
  onApply,
  diagnostics,
  completionProvider,
  enabled = true,
  inputClassName
}: VariablesDocumentEditorProps) {
  const containerRef = useRef<HTMLDivElement>(null);
  const editorRef = useRef<EditorView | null>(null);
  const callbacks = useRef({ onDraftChange, onApply, enabled });
  callbacks.current = { onDraftChange, onApply, enabled };
  const completionContext = useRef({ completionProvider, enabled });
  completionContext.current = { completionProvider, enabled };
  const completionRequest = useRef<AbortController | null>(null);
  const snippet = useRef<SnippetSession | null>(null);
  const [completionError, setCompletionError] = useState<string | null>(null);
  const configuration = useRef(new Compartment());
  const historyConfiguration = useRef(new Compartment());
  const diagnosticId = useId();
  const visibleDiagnostics =
    diagnostics?.source === value ? diagnostics.items : [];

  useLayoutEffect(() => {
    if (!containerRef.current) return;
    const editor = new EditorView({
      parent: containerRef.current,
      state: EditorState.create({
        doc: value,
        extensions: [
          configuration.current.of([]),
          EditorState.lineSeparator.of("\n"),
          historyConfiguration.current.of(history()),
          diagnosticField,
          EditorState.phrases.of({ Completions: "Variable completions" }),
          autocompletion({
            activateOnTypingDelay: 75,
            interactionDelay: 0,
            icons: false,
            tooltipClass: () => expressionStyles.CompletionTooltip,
            override: [
              async (context) => {
                const provider = completionContext.current.completionProvider;
                const view = context.view;
                if (!provider || !completionContext.current.enabled || !view)
                  return null;
                completionRequest.current?.abort();
                const controller = new AbortController();
                completionRequest.current = controller;
                context.addEventListener("abort", () => controller.abort(), {
                  onDocChange: true
                });
                const source = context.state.doc.toString();
                const current = () =>
                  !controller.signal.aborted &&
                  !context.aborted &&
                  completionContext.current.enabled &&
                  completionContext.current.completionProvider === provider &&
                  view.state.doc.toString() === source &&
                  view.state.selection.main.empty &&
                  view.state.selection.main.head === context.pos;
                try {
                  const result = await provider.complete(
                    { source, cursor: context.pos, manual: context.explicit },
                    controller.signal
                  );
                  if (!current()) return null;
                  setCompletionError(null);
                  return {
                    from: context.pos,
                    filter: false,
                    options: result.items.map((item) => ({
                      label: item.label,
                      displayLabel: item.signatures.length
                        ? item.signatures.join("\n")
                        : item.label,
                      detail: item.signatures.length ? undefined : item.detail,
                      apply: (editor: EditorView, selected: Completion) => {
                        if (!current()) return;
                        const { edit } = item;
                        const length =
                          source.length -
                          (edit.end - edit.start) +
                          edit.text.length;
                        if (
                          !Number.isInteger(edit.start) ||
                          !Number.isInteger(edit.end) ||
                          edit.start < 0 ||
                          edit.end < edit.start ||
                          edit.end > source.length ||
                          !Number.isInteger(edit.cursor) ||
                          edit.cursor < 0 ||
                          edit.cursor > length ||
                          (edit.tabstops ?? []).some(
                            (stop) =>
                              !Number.isInteger(stop.start) ||
                              !Number.isInteger(stop.end) ||
                              stop.start < 0 ||
                              stop.end < stop.start ||
                              stop.end > edit.text.length
                          )
                        ) {
                          setCompletionError(
                            "Invalid variable completion edit."
                          );
                          return;
                        }
                        const tabstops = (edit.tabstops ?? []).map((stop) => ({
                          ...stop,
                          start: edit.start + stop.start,
                          end: edit.start + stop.end
                        }));
                        const first = tabstops[0];
                        editor.dispatch({
                          changes: {
                            from: edit.start,
                            to: edit.end,
                            insert: edit.text
                          },
                          selection: first
                            ? { anchor: first.start, head: first.end }
                            : { anchor: edit.cursor },
                          annotations: pickedCompletion.of(selected),
                          scrollIntoView: true
                        });
                        if (first) {
                          snippet.current = {
                            tabstops,
                            activeTabstop: 0,
                            finalCursor: edit.cursor
                          };
                        }
                        editor.focus();
                      }
                    }))
                  };
                } catch (error: unknown) {
                  if (current()) {
                    setCompletionError(
                      error instanceof Error ? error.message : String(error)
                    );
                  }
                  return null;
                }
              }
            ]
          }),
          keymap.of([
            {
              key: "Tab",
              run: (view) => {
                const status = completionStatus(view.state);
                if (status === "active" && acceptCompletion(view)) return true;
                if (
                  status === "pending" &&
                  view.dom.querySelector(".cm-tooltip-autocomplete")
                )
                  return true;
                if (snippet.current) {
                  const next = nextSnippetStop(snippet.current, false);
                  snippet.current =
                    next.kind === "tabstop" ? next.snippet : null;
                  if (next.kind !== "cancel") {
                    const start =
                      next.kind === "finish" ? next.cursor : next.tabstop.start;
                    const end =
                      next.kind === "finish" ? next.cursor : next.tabstop.end;
                    view.dispatch({
                      selection: { anchor: start, head: end },
                      scrollIntoView: true
                    });
                  }
                  return true;
                }
                return false;
              }
            },
            {
              key: "Shift-Tab",
              run: (view) => {
                if (!snippet.current) return false;
                const next = nextSnippetStop(snippet.current, true);
                snippet.current = next.kind === "tabstop" ? next.snippet : null;
                if (next.kind === "tabstop") {
                  view.dispatch({
                    selection: {
                      anchor: next.tabstop.start,
                      head: next.tabstop.end
                    },
                    scrollIntoView: true
                  });
                }
                return true;
              }
            },
            {
              key: "Escape",
              run: (view) => {
                if (!snippet.current) return false;
                snippet.current = null;
                closeCompletion(view);
                return true;
              }
            },
            {
              key: "Mod-Enter",
              run: (view) => {
                if (!callbacks.current.enabled) return false;
                callbacks.current.onApply(view.state.doc.toString());
                return true;
              }
            },
            ...defaultKeymap,
            ...historyKeymap
          ]),
          EditorView.updateListener.of((update) => {
            if (update.docChanged) setCompletionError(null);
            if (update.docChanged && snippet.current) {
              snippet.current = adjustSnippetForEdit(
                snippet.current,
                update.startState.doc.toString(),
                update.state.doc.toString()
              );
            }
            if (update.selectionSet && !update.docChanged && snippet.current) {
              const active =
                snippet.current.tabstops[snippet.current.activeTabstop];
              const selection = update.state.selection.main;
              if (
                !active ||
                selection.from < active.start ||
                selection.to > active.end
              ) {
                snippet.current = null;
              }
            }
            if (
              update.docChanged &&
              !update.transactions.some((transaction) =>
                transaction.annotation(externalUpdate)
              )
            ) {
              callbacks.current.onDraftChange(update.state.doc.toString());
            }
          }),
          EditorView.domEventHandlers({
            blur: () => {
              snippet.current = null;
            }
          })
        ]
      })
    });
    editorRef.current = editor;
    return () => {
      completionRequest.current?.abort();
      snippet.current = null;
      editorRef.current = null;
      editor.destroy();
    };
  }, []);

  useLayoutEffect(() => {
    const editor = editorRef.current;
    const reopen =
      editor &&
      completionStatus(editor.state) !== null &&
      editor.hasFocus &&
      enabled &&
      completionProvider;
    completionRequest.current?.abort();
    completionRequest.current = null;
    if (!enabled) snippet.current = null;
    setCompletionError(null);
    if (editor) {
      closeCompletion(editor);
      if (reopen) startCompletion(editor);
    }
  }, [completionProvider, enabled]);

  useLayoutEffect(() => {
    const editor = editorRef.current;
    if (!editor || editor.state.doc.toString() === value) return;
    editor.dispatch({
      changes: { from: 0, to: editor.state.doc.length, insert: value },
      annotations: [
        externalUpdate.of(true),
        Transaction.addToHistory.of(false)
      ],
      effects: historyConfiguration.current.reconfigure([])
    });
    editor.dispatch({
      effects: historyConfiguration.current.reconfigure(history())
    });
  }, [value]);

  useLayoutEffect(() => {
    editorRef.current?.dispatch({ effects: setDiagnostics.of(diagnostics) });
  }, [diagnostics]);

  useLayoutEffect(() => {
    editorRef.current?.dispatch({
      effects: configuration.current.reconfigure([
        EditorState.readOnly.of(!enabled),
        EditorView.editable.of(enabled),
        EditorView.contentAttributes.of({
          "aria-label": ariaLabel,
          "aria-multiline": "true",
          "aria-invalid": String(visibleDiagnostics.length > 0),
          "aria-disabled": String(!enabled),
          ...(visibleDiagnostics.length
            ? { "aria-describedby": diagnosticId }
            : {}),
          class: inputClassName ?? "",
          autocorrect: "off",
          autocapitalize: "off",
          spellcheck: "false"
        })
      ])
    });
  }, [
    enabled,
    ariaLabel,
    inputClassName,
    diagnosticId,
    visibleDiagnostics.length
  ]);

  return (
    <div className={styles.Control}>
      <div ref={containerRef} className={styles.Editor} />
      {visibleDiagnostics.length > 0 && (
        <ul
          id={diagnosticId}
          className={styles.Diagnostics}
          aria-label="Document diagnostics"
        >
          {visibleDiagnostics.map((diagnostic, index) => (
            <li key={index}>{diagnostic.message}</li>
          ))}
        </ul>
      )}
      {completionError && <p role="alert">{completionError}</p>}
      <button
        type="button"
        disabled={!enabled}
        onClick={() => {
          const editor = editorRef.current;
          if (editor) onApply(editor.state.doc.toString());
        }}
      >
        Apply
      </button>
    </div>
  );
}
