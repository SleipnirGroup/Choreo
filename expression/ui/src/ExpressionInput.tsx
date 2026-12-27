import { useEffect, useId, useRef, useState, type ReactNode } from "react";
import {
  acceptCompletion,
  closeCompletion,
  completionStatus,
  pickedCompletion,
  startCompletion,
  type Completion
} from "@codemirror/autocomplete";
import { EditorView } from "@codemirror/view";
import type { AssistanceProvider, CompletionItem } from "./types";
import styles from "./ExpressionInput.module.css";
import {
  adjustSnippetForEdit,
  nextSnippetStop,
  type SnippetSession,
  type SnippetTabstop
} from "./expressionSnippet";
import { useExpressionAssistance } from "./useExpressionAssistance";
import {
  externalUpdate,
  useExpressionEditor,
  type ExpressionEditorHandlers
} from "./useExpressionEditor";

/** Configuration and callbacks for a controlled expression editor. */
export interface ExpressionInputProps {
  /** Optional content rendered before the input. */
  label?: ReactNode;
  /** Accessible name of the input. */
  ariaLabel: string;
  /** Committed expression supplied by the host. */
  value: string;
  /** Whether editing and assistance are enabled; defaults to true. */
  enabled?: boolean;
  /** Whether to show the evaluated value preview; defaults to true. */
  showPreview?: boolean;
  /** Additional CSS class applied to the editable element. */
  inputClassName?: string;
  /** Optional, stable assistance provider for the current editor context. */
  provider?: AssistanceProvider;
  /**
   * Reports draft changes and restoration of the committed value.
   * @param draft - Current draft or restored committed value.
   * @returns Nothing.
   */
  onDraftChange?: (draft: string) => void;
  /**
   * Saves a nonempty, trimmed draft.
   * @param expression - Trimmed expression to save.
   * @returns Nothing on success, or false to display a save error; may be async.
   */
  onCommit: (expression: string) => void | boolean | Promise<void | boolean>;
}

/**
 * Edits a controlled expression with asynchronous analysis and completion.
 * Drafts commit on blur or Enter and may be discarded with Escape.
 * @param props - Controlled value, assistance provider, and editing callbacks.
 * @returns The expression input and any visible assistance or error.
 */
export default function ExpressionInput({
  label,
  ariaLabel,
  value,
  enabled = true,
  showPreview = true,
  inputClassName,
  provider,
  onDraftChange,
  onCommit
}: ExpressionInputProps) {
  const [text, setText] = useState(value);
  const [isValid, setIsValid] = useState(true);
  const [commitError, setCommitError] = useState<string | null>(null);
  const [focused, setFocused] = useState(false);
  const [caret, setCaret] = useState(0);
  const [dismissed, setDismissedState] = useState(false);
  const [manual, setManual] = useState(false);
  const [snippet, setSnippet] = useState<SnippetSession | null>(null);
  const editorRef = useRef<EditorView | null>(null);
  const valueRef = useRef(value);
  valueRef.current = value;
  const editorHandlers = useRef<ExpressionEditorHandlers>(null);
  const diagnosticId = useId();
  const cancelBlurRef = useRef(false);
  const editVersionRef = useRef(0);
  const manualRef = useRef(false);
  const dismissedRef = useRef(false);

  function setDismissed(value: boolean) {
    dismissedRef.current = value;
    setDismissedState(value);
  }

  useEffect(() => {
    editVersionRef.current += 1;
    setText(value);
    setIsValid(true);
    setCommitError(null);
    setSnippet(null);
  }, [value]);

  const {
    hintContext,
    completionSourceRef,
    setCompletion,
    setAnalysisError,
    assistanceActive,
    completed,
    pendingCompletion,
    displayCompletion,
    diagnosticCompletion,
    analysis,
    analysisPending,
    argumentMismatch,
    mismatch,
    selectedDiagnostic,
    diagnostic,
    showSignature,
    analysisError
  } = useExpressionAssistance({
    text,
    value,
    enabled,
    provider,
    focused,
    caret,
    manual,
    dismissed,
    manualRef,
    editorRef,
    applyCompletion
  });

  /**
   * Checks the editor's minimum requirement that a draft is not empty.
   * @param source - Draft text to validate.
   * @returns True if the trimmed draft contains text.
   */
  function validate(source: string): boolean {
    return source.trim().length > 0;
  }

  /**
   * Submits a changed, nonempty draft and restores the controlled value.
   * @returns A promise that resolves after the commit attempt.
   */
  async function commit() {
    const draft = text.trim();
    const version = ++editVersionRef.current;
    setIsValid(true);
    setAnalysisError(null);
    setCommitError(null);
    function restore() {
      if (version !== editVersionRef.current || !editorRef.current) return;
      setText(valueRef.current);
      onDraftChange?.(valueRef.current);
    }
    if (!validate(draft)) {
      restore();
      setCommitError("Expression cannot be empty.");
      return;
    }
    if (draft !== value) {
      try {
        const result = await onCommit(draft);
        if (result === false && version === editVersionRef.current) {
          restore();
          setCommitError("Expression was not saved.");
        } else if (result !== false) {
          requestAnimationFrame(restore);
        }
      } catch (error) {
        if (version === editVersionRef.current) {
          restore();
          setCommitError(
            error instanceof Error ? error.message : String(error)
          );
        }
      }
    } else {
      restore();
    }
  }

  /**
   * Applies a completion's text edit and restores focus at its cursor offset.
   * @param editor - CodeMirror view receiving the edit.
   * @param option - Completion containing the replacement and cursor position.
   * @param selected - CodeMirror completion selected by the user.
   * @param source - Expression used to compute the completion.
   * @param cursor - Caret position used to compute the completion.
   * @param sourceProvider - Provider that produced the completion.
   * @returns Nothing.
   */
  function applyCompletion(
    editor: EditorView,
    option: CompletionItem,
    selected: Completion,
    source: string,
    cursor: number,
    sourceProvider: AssistanceProvider
  ) {
    if (
      hintContext.current.provider !== sourceProvider ||
      !hintContext.current.enabled ||
      editor.state.doc.toString() !== source ||
      editor.state.selection.main.from !== cursor
    )
      return;
    const { edit } = option;
    const tabstops = (edit.tabstops ?? []).map((tabstop) => ({
      ...tabstop,
      start: edit.start + tabstop.start,
      end: edit.start + tabstop.end
    }));
    const nextSnippet =
      tabstops.length > 0
        ? { tabstops, activeTabstop: 0, finalCursor: edit.cursor }
        : null;
    const firstTabstop = nextSnippet?.tabstops[0];
    editor.dispatch({
      changes: { from: edit.start, to: edit.end, insert: edit.text },
      selection: firstTabstop
        ? { anchor: firstTabstop.start, head: firstTabstop.end }
        : { anchor: edit.cursor },
      annotations: pickedCompletion.of(selected),
      scrollIntoView: true
    });
    setCompletion(null);
    if (nextSnippet) setSnippet(nextSnippet);
    setDismissed(false);
    manualRef.current = false;
    setManual(false);
    editor.focus();
  }

  /**
   * Focuses and selects a snippet tab-stop range.
   * @param tabstop - Tab stop to select in the input.
   * @returns Nothing.
   */
  function selectSnippetTabstop(tabstop: SnippetTabstop) {
    setCaret(tabstop.start);
    requestAnimationFrame(() => {
      const editor = editorRef.current;
      if (editor) {
        editor.focus();
        editor.dispatch({
          selection: { anchor: tabstop.start, head: tabstop.end },
          scrollIntoView: true
        });
      }
    });
  }

  editorHandlers.current = {
    /**
     * Synchronizes editor changes and selection with the React state.
     * @param update - CodeMirror document or selection update.
     * @returns Nothing.
     */
    update(update) {
      if (
        update.docChanged &&
        !update.transactions.some((transaction) =>
          transaction.annotation(externalUpdate)
        )
      ) {
        const next = update.state.doc.toString();
        const previous = update.startState.doc.toString();
        editVersionRef.current += 1;
        setText(next);
        setSnippet((current) =>
          current ? adjustSnippetForEdit(current, previous, next) : null
        );
        setDismissed(false);
        manualRef.current = false;
        setManual(false);
        onDraftChange?.(next);
        setIsValid(validate(next));
        setCommitError(null);
        setAnalysisError(null);
      }
      if (update.docChanged || update.selectionSet) {
        setCaret(update.state.selection.main.from);
      }
      if (
        ((update.selectionSet && !update.docChanged) ||
          (update.docChanged &&
            !update.transactions.some(
              (transaction) =>
                transaction.isUserEvent("input.type") ||
                transaction.annotation(externalUpdate) ||
                transaction.annotation(pickedCompletion)
            ))) &&
        !snippet &&
        (!dismissed || update.docChanged) &&
        update.view.hasFocus &&
        update.state.doc.toString() !== value
      ) {
        const editor = update.view;
        const source = update.state.doc.toString();
        const position = update.state.selection.main.from;
        requestAnimationFrame(() => {
          if (
            editor.hasFocus &&
            !dismissedRef.current &&
            editor.state.doc.toString() === source &&
            editor.state.selection.main.from === position
          ) {
            startCompletion(editor);
          }
        });
      }
    },
    /**
     * Activates assistance when the editor gains focus.
     * @returns Nothing.
     */
    focus() {
      setFocused(true);
      setDismissed(false);
      manualRef.current = false;
      setManual(false);
      setCaret(editorRef.current?.state.selection.main.from ?? 0);
    },
    /**
     * Ends snippet editing and commits the draft on blur.
     * @returns Nothing.
     */
    blur() {
      setFocused(false);
      setSnippet(null);
      if (cancelBlurRef.current) {
        cancelBlurRef.current = false;
      } else {
        void commit();
      }
    },
    /**
     * Handles editor-specific completion, snippet, and commit shortcuts.
     * @param event - Keyboard event from the editable element.
     * @returns Nothing.
     */
    keydown(event) {
      if (event.ctrlKey && event.code === "Space") {
        event.preventDefault();
        event.stopPropagation();
        setDismissed(false);
        manualRef.current = true;
        setManual(true);
        if (editorRef.current) startCompletion(editorRef.current);
        return;
      }
      const editor = editorRef.current;
      const status = editor ? completionStatus(editor.state) : null;
      const hasPopup = Boolean(
        editor?.dom.querySelector(".cm-tooltip-autocomplete")
      );
      if (
        event.key === "Tab" &&
        !event.shiftKey &&
        !event.ctrlKey &&
        !event.altKey &&
        !event.metaKey
      ) {
        if (status === "pending" && (hasPopup || manual)) {
          event.preventDefault();
          return;
        }
        if (status === "active" && editor && acceptCompletion(editor)) {
          event.preventDefault();
          return;
        }
      }
      if (event.key === "Tab" && snippet) {
        event.preventDefault();
        const next = nextSnippetStop(snippet, event.shiftKey);
        if (next.kind === "cancel") {
          setSnippet(null);
          return;
        }
        if (next.kind === "finish") {
          setSnippet(null);
          setCaret(next.cursor);
          requestAnimationFrame(() => {
            const editor = editorRef.current;
            if (editor) {
              editor.focus();
              editor.dispatch({
                selection: { anchor: next.cursor },
                scrollIntoView: true
              });
            }
          });
          return;
        }
        setSnippet(next.snippet);
        selectSnippetTabstop(next.tabstop);
        return;
      }
      if (event.key === "Escape" && snippet) {
        event.preventDefault();
        event.stopPropagation();
        if (editorRef.current) closeCompletion(editorRef.current);
        setSnippet(null);
        setDismissed(true);
        manualRef.current = false;
        setManual(false);
        return;
      }
      if (
        status === "pending" &&
        (hasPopup || manual) &&
        ["ArrowDown", "ArrowUp", "PageDown", "PageUp", "Tab", "Enter"].includes(
          event.key
        )
      ) {
        event.preventDefault();
        return;
      }
      if (event.key === "Enter") {
        if (status === "active") return;
        event.preventDefault();
        editorRef.current?.contentDOM.blur();
      }
      if (event.key === "Escape") {
        event.preventDefault();
        event.stopPropagation();
        if ((hasPopup || (manual && !dismissed)) && editor) {
          closeCompletion(editor);
          setDismissed(true);
          manualRef.current = false;
          setManual(false);
          return;
        }
        editVersionRef.current += 1;
        cancelBlurRef.current = true;
        setText(value);
        onDraftChange?.(value);
        setIsValid(true);
        setCommitError(null);
        setAnalysisError(null);
        editorRef.current?.contentDOM.blur();
      }
    }
  };

  const editorContainerRef = useExpressionEditor({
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
    invalid:
      !isValid ||
      analysis?.status === "invalid" ||
      Boolean(
        mismatch || argumentMismatch || diagnosticCompletion?.syntaxDiagnostic
      ),
    diagnostic,
    diagnosticId,
    ariaLabel,
    inputClassName
  });

  return (
    <>
      {label}
      <div className={styles.ExpressionControl}>
        <div ref={editorContainerRef} className={styles.ExpressionEditor} />
        {diagnostic && (
          <div id={diagnosticId} className={styles.Diagnostic} role="alert">
            {diagnostic}
          </div>
        )}
        {showPreview && enabled && provider && (
          <div
            className={styles.Preview}
            role="status"
            aria-label="Expression preview"
            aria-busy={analysisPending}
          >
            {analysisError
              ? "Preview unavailable."
              : analysis
                ? (analysis.preview ?? "Preview unavailable.")
                : "Evaluating..."}
            {analysis && analysisPending ? " (updating...)" : ""}
          </div>
        )}
        {assistanceActive && !dismissed && pendingCompletion && (
          <div role="status">Updating suggestions...</div>
        )}
        {manual && !dismissed && completed && completed.items.length === 0 && (
          <div role="status">No suggestions</div>
        )}
        {commitError && <span role="alert">{commitError}</span>}
      </div>
    </>
  );
}
