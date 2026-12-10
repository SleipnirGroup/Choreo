import { useLayoutEffect, useRef, type RefObject } from "react";
import {
  autocompletion,
  closeCompletion,
  completionStatus,
  startCompletion,
  type CompletionContext,
  type CompletionResult as CodeMirrorCompletionResult
} from "@codemirror/autocomplete";
import { defaultKeymap, history, historyKeymap } from "@codemirror/commands";
import {
  Annotation,
  Compartment,
  EditorState,
  Prec,
  StateEffect,
  StateField,
  Transaction
} from "@codemirror/state";
import {
  Decoration,
  EditorView,
  keymap,
  showTooltip,
  type Tooltip,
  type ViewUpdate
} from "@codemirror/view";
import type { AssistanceProvider, CompletionResult } from "./types";
import type { SelectedDiagnostic } from "./expressionDiagnostic";
import {
  diagnosticDecorationField,
  diagnosticDecorations,
  expressionHighlighting,
  inlayDecorationField,
  setDiagnosticDecorations,
  setInlayDecorations
} from "./expressionDecorations";
import styles from "./ExpressionInput.module.css";

export const externalUpdate = Annotation.define<boolean>();
const setSignatureTooltip = StateEffect.define<Tooltip | null>();
const signatureTooltip = StateField.define<Tooltip | null>({
  create: () => null,
  update(value, transaction) {
    for (const effect of transaction.effects) {
      if (effect.is(setSignatureTooltip)) return effect.value;
    }
    return value && transaction.docChanged
      ? { ...value, pos: transaction.changes.mapPos(value.pos) }
      : value;
  },
  provide: (field) => showTooltip.from(field)
});

export interface ExpressionEditorHandlers {
  update: (update: ViewUpdate) => void;
  focus: () => void;
  blur: () => void;
  keydown: (event: KeyboardEvent) => void;
}

interface ExpressionEditorOptions {
  editorRef: RefObject<EditorView | null>;
  editorHandlers: RefObject<ExpressionEditorHandlers | null>;
  completionSourceRef: RefObject<
    | ((
        context: CompletionContext
      ) => Promise<CodeMirrorCompletionResult | null>)
    | null
  >;
  valueRef: RefObject<string>;
  manualRef: RefObject<boolean>;
  value: string;
  text: string;
  enabled: boolean;
  provider?: AssistanceProvider;
  selectedDiagnostic: SelectedDiagnostic | null;
  displayCompletion: CompletionResult | null;
  showSignature: boolean;
  caret: number;
  invalid: boolean;
  diagnostic?: string;
  diagnosticId: string;
  ariaLabel: string;
  inputClassName?: string;
}

export function useExpressionEditor({
  editorRef,
  editorHandlers,
  completionSourceRef,
  valueRef,
  manualRef,
  value,
  text,
  enabled,
  provider,
  selectedDiagnostic,
  displayCompletion,
  showSignature,
  caret,
  invalid,
  diagnostic,
  diagnosticId,
  ariaLabel,
  inputClassName
}: ExpressionEditorOptions) {
  const editorContainerRef = useRef<HTMLDivElement | null>(null);
  const editorConfiguration = useRef(new Compartment());
  useLayoutEffect(() => {
    const container = editorContainerRef.current;
    if (!container) {
      return;
    }
    const editor = new EditorView({
      doc: value,
      parent: container,
      extensions: [
        editorConfiguration.current.of([]),
        inlayDecorationField,
        diagnosticDecorationField,
        expressionHighlighting,
        signatureTooltip,
        history(),
        EditorState.phrases.of({ Completions: "Expression completions" }),
        Prec.highest(
          EditorView.contentAttributes.of((view) =>
            completionStatus(view.state) === "pending"
              ? { "aria-busy": "true", "aria-activedescendant": "" }
              : null
          )
        ),
        autocompletion({
          override: [
            (context) => completionSourceRef.current?.(context) ?? null
          ],
          activateOnTypingDelay: 75,
          interactionDelay: 0,
          icons: false,
          tooltipClass: () => styles.CompletionTooltip,
          addToOptions: [
            {
              position: 80,
              render: (completion) => {
                if (
                  !("detailText" in completion) ||
                  typeof completion.detailText !== "string" ||
                  !completion.detailText
                ) {
                  return null;
                }
                const detail = document.createElement("span");
                detail.className = styles.CompletionType;
                detail.textContent = completion.detailText;
                return detail;
              }
            }
          ]
        }),
        keymap.of([...defaultKeymap, ...historyKeymap]),
        EditorState.changeFilter.of(
          (transaction) => transaction.newDoc.lines === 1
        ),
        EditorView.updateListener.of((update) =>
          editorHandlers.current?.update(update)
        ),
        Prec.highest(
          EditorView.domEventHandlers({
            focus: () => editorHandlers.current?.focus(),
            blur: () => editorHandlers.current?.blur(),
            keydown: (event) => {
              editorHandlers.current?.keydown(event);
              return event.defaultPrevented;
            },
            click: (event) => event.stopPropagation(),
            paste: (event, view) => {
              const text = event.clipboardData?.getData("text/plain");
              if (
                !view.state.readOnly &&
                text !== undefined &&
                /[\r\n]/.test(text)
              ) {
                event.preventDefault();
                view.dispatch({
                  ...view.state.replaceSelection(text.replace(/[\r\n]/g, "")),
                  annotations: Transaction.userEvent.of("input.paste")
                });
                return true;
              }
              return false;
            }
          })
        )
      ]
    });
    editorRef.current = editor;
    return () => {
      editorRef.current = null;
      editor.destroy();
    };
  }, []);

  useLayoutEffect(() => {
    const editor = editorRef.current;
    if (editor && editor.state.doc.toString() !== text) {
      editor.dispatch({
        changes: { from: 0, to: editor.state.doc.length, insert: text },
        annotations: externalUpdate.of(true)
      });
    }
  }, [text]);

  useLayoutEffect(() => {
    const editor = editorRef.current;
    if (!editor) return;
    editor.dispatch({
      effects: setInlayDecorations.of(Decoration.none)
    });
    closeCompletion(editor);
    if (
      enabled &&
      provider &&
      editor.hasFocus &&
      (manualRef.current || editor.state.doc.toString() !== valueRef.current)
    ) {
      startCompletion(editor);
    }
  }, [enabled, provider]);

  useLayoutEffect(() => {
    const editor = editorRef.current;
    if (!editor) return;
    editor.dispatch({
      effects: setDiagnosticDecorations.of(
        selectedDiagnostic?.source === editor.state.doc.toString()
          ? diagnosticDecorations(
              selectedDiagnostic.source,
              selectedDiagnostic.range?.from,
              selectedDiagnostic.range?.to
            )
          : Decoration.none
      )
    });
  }, [
    selectedDiagnostic?.source,
    selectedDiagnostic?.range?.from,
    selectedDiagnostic?.range?.to
  ]);

  useLayoutEffect(() => {
    const editor = editorRef.current;
    if (!editor) return;
    const signatures = displayCompletion?.signatures ?? [];
    const activeParameter = displayCompletion?.activeParameter;
    editor.dispatch({
      effects: setSignatureTooltip.of(
        showSignature
          ? {
              pos: Math.min(caret, editor.state.doc.length),
              above: true,
              create: () => {
                const dom = document.createElement("div");
                dom.className = styles.SignatureHelp;
                dom.setAttribute("role", "region");
                dom.setAttribute("aria-label", "Expression signature help");
                for (const signature of signatures) {
                  const line = document.createElement("div");
                  const active =
                    signature.parameters[activeParameter ?? -1]?.label;
                  if (active) {
                    line.append(
                      document.createTextNode(
                        signature.label.slice(0, active[0])
                      )
                    );
                    const strong = document.createElement("strong");
                    strong.textContent = signature.label.slice(
                      active[0],
                      active[1]
                    );
                    line.append(
                      strong,
                      document.createTextNode(signature.label.slice(active[1]))
                    );
                  } else {
                    line.textContent = signature.label;
                  }
                  dom.appendChild(line);
                }
                return { dom };
              }
            }
          : null
      )
    });
  }, [showSignature, caret, displayCompletion]);

  useLayoutEffect(() => {
    const editor = editorRef.current;
    if (!editor) {
      return;
    }
    editor.dispatch({
      effects: editorConfiguration.current.reconfigure([
        EditorState.readOnly.of(!enabled),
        EditorView.editable.of(enabled),
        EditorView.contentAttributes.of({
          "aria-label": ariaLabel,
          "aria-multiline": "false",
          "aria-invalid": String(invalid),
          "aria-disabled": String(!enabled),
          ...(diagnostic ? { "aria-describedby": diagnosticId } : {}),
          ...(enabled ? {} : { tabindex: "-1" }),
          class: `${inputClassName ?? ""} ${styles.ExpressionInput} ${invalid ? styles.Invalid : ""}`,
          autocorrect: "off",
          autocapitalize: "off",
          spellcheck: "false"
        })
      ])
    });
  }, [enabled, ariaLabel, inputClassName, invalid, diagnostic, diagnosticId]);
  return editorContainerRef;
}
