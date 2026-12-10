import {
  useEffect,
  useId,
  useLayoutEffect,
  useRef,
  useState,
  type ReactNode
} from "react";
import { createPortal } from "react-dom";
import { defaultKeymap, history, historyKeymap } from "@codemirror/commands";
import {
  Annotation,
  Compartment,
  EditorState,
  Prec,
  Transaction
} from "@codemirror/state";
import {
  Decoration,
  EditorView,
  keymap,
  type ViewUpdate
} from "@codemirror/view";
import type {
  AnalysisResult,
  AssistanceProvider,
  CompletionItem,
  CompletionResult
} from "./types";
import styles from "./ExpressionInput.module.css";
import {
  diagnosticDecorationField,
  diagnosticDecorations,
  expressionHighlighting,
  inlayDecorations,
  inlayDecorationField,
  setDiagnosticDecorations,
  setInlayDecorations
} from "./expressionDecorations";

const externalUpdate = Annotation.define<boolean>();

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

type SnippetTabstop = NonNullable<CompletionItem["edit"]["tabstops"]>[number];

interface SnippetSession {
  tabstops: SnippetTabstop[];
  activeTabstop: number;
  finalCursor: number;
}

/**
 * Updates snippet ranges after an edit within the active tab stop.
 * @param snippet - Current snippet session.
 * @param previous - Expression text before the edit.
 * @param next - Expression text after the edit.
 * @returns The updated session, or null if the edit leaves the active stop.
 */
function adjustSnippetForEdit(
  snippet: SnippetSession,
  previous: string,
  next: string
): SnippetSession | null {
  let start = 0;
  while (
    start < previous.length &&
    start < next.length &&
    previous[start] === next[start]
  ) {
    start += 1;
  }
  let previousEnd = previous.length;
  let nextEnd = next.length;
  while (
    previousEnd > start &&
    nextEnd > start &&
    previous[previousEnd - 1] === next[nextEnd - 1]
  ) {
    previousEnd -= 1;
    nextEnd -= 1;
  }
  const delta = nextEnd - previousEnd;
  const active = snippet.tabstops[snippet.activeTabstop];
  if (!active || start < active.start || previousEnd > active.end) {
    return null;
  }
  return {
    ...snippet,
    tabstops: snippet.tabstops.map((tabstop, index) => {
      if (index === snippet.activeTabstop) {
        return {
          ...tabstop,
          end: Math.max(tabstop.start, tabstop.end + delta)
        };
      }
      if (tabstop.start >= previousEnd) {
        return {
          ...tabstop,
          start: tabstop.start + delta,
          end: tabstop.end + delta
        };
      }
      return tabstop;
    }),
    finalCursor:
      start <= snippet.finalCursor
        ? snippet.finalCursor + delta
        : snippet.finalCursor
  };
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
  const [analysisState, setAnalysisState] = useState<{
    source: string;
    provider: AssistanceProvider;
    result: AnalysisResult;
  } | null>(null);
  const [analysisError, setAnalysisError] = useState<string | null>(null);
  const [completion, setCompletion] = useState<{
    key: string;
    source: string;
    provider: AssistanceProvider;
    result: CompletionResult;
  } | null>(null);
  const [completionError, setCompletionError] = useState<string | null>(null);
  const [hintError, setHintError] = useState<string | null>(null);
  const [dismissed, setDismissed] = useState(false);
  const [manual, setManual] = useState(false);
  const [selectedOption, setSelectedOption] = useState(0);
  const [snippet, setSnippet] = useState<SnippetSession | null>(null);
  const [popupPosition, setPopupPosition] = useState({
    left: 0,
    top: 0,
    font: ""
  });
  const [signaturePosition, setSignaturePosition] = useState({
    left: 0,
    top: 0,
    font: ""
  });
  const editorContainerRef = useRef<HTMLDivElement | null>(null);
  const editorRef = useRef<EditorView | null>(null);
  const valueRef = useRef(value);
  valueRef.current = value;
  const hintContext = useRef({ enabled, provider });
  hintContext.current = { enabled, provider };
  const editorConfiguration = useRef(new Compartment());
  const editorHandlers = useRef<{
    update: (update: ViewUpdate) => void;
    focus: () => void;
    blur: () => void;
    keydown: (event: KeyboardEvent) => void;
  }>(null);
  const popupRef = useRef<HTMLDivElement | null>(null);
  const signatureRef = useRef<HTMLDivElement | null>(null);
  const listId = useId();
  const diagnosticId = useId();
  const cancelBlurRef = useRef(false);
  const editVersionRef = useRef(0);
  const editing = focused && text !== value;
  const assistanceActive = focused && (editing || manual);
  const completionKey = JSON.stringify({
    expression: text,
    cursor: Math.min(caret, text.length),
    manual
  });

  useEffect(() => {
    editVersionRef.current += 1;
    setText(value);
    setIsValid(true);
    setCommitError(null);
    setSnippet(null);
  }, [value]);

  useEffect(() => {
    setAnalysisState(null);
  }, [enabled, provider]);

  useEffect(() => {
    setAnalysisError(null);
    if (!enabled || !provider) {
      return;
    }
    let active = true;
    const controller = new AbortController();
    function current() {
      return (
        active &&
        hintContext.current.enabled &&
        hintContext.current.provider === provider &&
        editorRef.current?.state.doc.toString() === text
      );
    }
    const timer = window.setTimeout(() => {
      provider.analyze(text, controller.signal).then(
        (result) => {
          if (current()) {
            setAnalysisState({ source: text, provider, result });
            setAnalysisError(null);
          }
        },
        (error: unknown) => {
          if (current()) {
            setAnalysisState(null);
            setAnalysisError(
              error instanceof Error ? error.message : String(error)
            );
          }
        }
      );
    }, 250);
    return () => {
      active = false;
      controller.abort();
      window.clearTimeout(timer);
    };
  }, [enabled, provider, text]);

  useEffect(() => {
    setCompletionError(null);
    if (!enabled || !provider) {
      setCompletion(null);
      return;
    }
    if (!focused) return;
    let active = true;
    const controller = new AbortController();
    const request = {
      expression: text,
      cursor: Math.min(caret, text.length),
      manual
    };
    const timer = window.setTimeout(() => {
      provider.complete(request, controller.signal).then(
        (result) => {
          if (active) {
            setCompletion({
              key: completionKey,
              source: text,
              provider,
              result
            });
          }
        },
        (error: unknown) => {
          if (active) {
            setCompletion(null);
            setCompletionError(
              error instanceof Error ? error.message : String(error)
            );
          }
        }
      );
    }, 75);
    return () => {
      active = false;
      controller.abort();
      window.clearTimeout(timer);
    };
  }, [focused, enabled, completionKey, provider]);

  useEffect(() => {
    return () => {
      provider?.close?.();
    };
  }, [provider]);

  useEffect(() => {
    setHintError(null);
    if (!enabled || !provider?.inlayHints) return;
    const getHints = provider.inlayHints;
    let active = true;
    const controller = new AbortController();
    /** @returns The editor if this request still matches its text and context. */
    function currentEditor() {
      const editor = editorRef.current;
      return active &&
        hintContext.current.enabled &&
        hintContext.current.provider === provider &&
        editor?.state.doc.toString() === text
        ? editor
        : null;
    }
    const timer = window.setTimeout(() => {
      getHints.call(provider, text, controller.signal).then(
        (result) => {
          const editor = currentEditor();
          if (!editor) return;
          if (
            result.some(
              (hint) =>
                !Number.isInteger(hint.position) ||
                hint.position < 0 ||
                hint.position > text.length ||
                typeof hint.label !== "string"
            )
          ) {
            editor.dispatch({
              effects: setInlayDecorations.of(Decoration.none)
            });
            setHintError("Invalid expression parameter hint.");
            return;
          }
          editor.dispatch({
            effects: setInlayDecorations.of(inlayDecorations(result))
          });
        },
        (error: unknown) => {
          const editor = currentEditor();
          if (editor) {
            editor.dispatch({
              effects: setInlayDecorations.of(Decoration.none)
            });
            setHintError(
              error instanceof Error ? error.message : String(error)
            );
          }
        }
      );
    }, 75);
    return () => {
      active = false;
      controller.abort();
      window.clearTimeout(timer);
    };
  }, [text, enabled, provider]);

  const completed =
    focused &&
    enabled &&
    completion?.key === completionKey &&
    completion.provider === provider
      ? completion.result
      : null;
  const pendingCompletion =
    assistanceActive &&
    enabled &&
    Boolean(provider) &&
    !completed &&
    !completionError;
  const retainedCompletion =
    enabled && completion && completion.provider === provider && !completed
      ? completion.result
      : null;
  const options = assistanceActive
    ? (completed?.items ?? retainedCompletion?.items ?? [])
    : [];
  const displayCompletion = completed ?? retainedCompletion;
  const visibleSignatures = displayCompletion?.signatures ?? [];
  const selectedCompletion =
    options[Math.min(selectedOption, options.length - 1)];
  const analysis =
    enabled && analysisState && analysisState.provider === provider
      ? analysisState.result
      : null;
  const analysisPending = Boolean(
    enabled &&
    provider &&
    !analysisError &&
    (!analysisState ||
      analysisState.provider !== provider ||
      analysisState.source !== text)
  );
  const argumentMismatch =
    analysis?.status !== "valid"
      ? displayCompletion?.argumentDiagnostic
      : undefined;
  const preview = analysis?.preview;
  const mismatch = analysis?.mismatch;
  const diagnostic =
    analysisError ??
    completionError ??
    hintError ??
    argumentMismatch ??
    mismatch ??
    analysis?.diagnostic ??
    displayCompletion?.syntaxDiagnostic;
  const showAssistance =
    focused && enabled && !dismissed && Boolean(options.length || manual);
  const showSignature = focused && !dismissed && visibleSignatures.length > 0;
  const localSyntaxRange =
    displayCompletion?.syntaxDiagnosticOffset !== undefined &&
    displayCompletion.syntaxDiagnosticEndOffset !== undefined &&
    displayCompletion.syntaxDiagnosticEndOffset >
      displayCompletion.syntaxDiagnosticOffset &&
    completion?.source === analysisState?.source
      ? {
          from: displayCompletion.syntaxDiagnosticOffset,
          to: displayCompletion.syntaxDiagnosticEndOffset
        }
      : undefined;
  const diagnosticRange =
    diagnostic && diagnostic === argumentMismatch
      ? displayCompletion?.argumentDiagnosticRange
      : diagnostic && diagnostic === analysis?.diagnostic
        ? analysis.diagnosticEndOffset === undefined &&
          localSyntaxRange &&
          (analysis.diagnosticOffset === localSyntaxRange.from ||
            (analysis.diagnosticKind === "syntax" &&
              displayCompletion?.syntaxDiagnosticKind ===
                "unterminated-string" &&
              analysis.diagnosticOffset === localSyntaxRange.to))
          ? localSyntaxRange
          : {
              from: analysis.diagnosticOffset,
              to: analysis.diagnosticEndOffset
            }
        : diagnostic && diagnostic === displayCompletion?.syntaxDiagnostic
          ? {
              from: displayCompletion.syntaxDiagnosticOffset,
              to: displayCompletion.syntaxDiagnosticEndOffset
            }
          : undefined;
  const diagnosticOwner =
    diagnostic && diagnostic === argumentMismatch
      ? completion
      : diagnostic && diagnostic === analysis?.diagnostic
        ? analysisState
        : diagnostic && diagnostic === displayCompletion?.syntaxDiagnostic
          ? completion
          : null;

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

  useLayoutEffect(() => {
    const editor = editorRef.current;
    const popup = popupRef.current;
    const signature = signatureRef.current;
    if (!editor || (!popup && !signature)) {
      return;
    }
    /**
     * Positions the assistance popup near the caret within the viewport.
     * @returns Nothing.
     */
    function updatePosition() {
      if (!editor) {
        return;
      }
      const inputRect = editor.dom.getBoundingClientRect();
      const inputStyle = getComputedStyle(editor.contentDOM);
      const cursor = editor.coordsAtPos(
        Math.min(editor.state.selection.main.from, editor.state.doc.length)
      );
      const caretX = Math.max(
        inputRect.left,
        Math.min(inputRect.right, cursor?.left ?? inputRect.left)
      );
      const margin = 8;
      const gap = 4;
      const font = inputStyle.font;
      function horizontalPosition(element: HTMLDivElement) {
        const rect = element.getBoundingClientRect();
        const left = Math.max(
          margin,
          Math.min(caretX, window.innerWidth - rect.width - margin)
        );
        return { left, rect };
      }
      let signatureTop: number | undefined;
      let signatureHeight = 0;
      if (signature) {
        const { left, rect } = horizontalPosition(signature);
        signatureHeight = rect.height;
        const above = inputRect.top - rect.height - gap;
        const below = inputRect.bottom + gap;
        signatureTop = Math.max(
          margin,
          above >= margin
            ? above
            : Math.min(below, window.innerHeight - rect.height - margin)
        );
        const next = { left, top: signatureTop, font };
        setSignaturePosition((previous) =>
          previous.left === next.left &&
          previous.top === next.top &&
          previous.font === font
            ? previous
            : next
        );
      }
      if (popup) {
        const { left, rect } = horizontalPosition(popup);
        const below =
          signatureTop !== undefined && signatureTop >= inputRect.bottom
            ? signatureTop + signatureHeight + gap
            : inputRect.bottom + gap;
        const above =
          signatureTop !== undefined && signatureTop < inputRect.bottom
            ? signatureTop - rect.height - gap
            : inputRect.top - rect.height - gap;
        const top =
          below + rect.height <= window.innerHeight - margin
            ? below
            : Math.max(margin, above);
        const next = { left, top, font };
        setPopupPosition((previous) =>
          previous.left === next.left &&
          previous.top === next.top &&
          previous.font === font
            ? previous
            : next
        );
      }
    }
    updatePosition();
    const observer = new ResizeObserver(updatePosition);
    observer.observe(editor.dom);
    if (popup) observer.observe(popup);
    if (signature) observer.observe(signature);
    window.addEventListener("resize", updatePosition);
    document.addEventListener("scroll", updatePosition, true);
    return () => {
      observer.disconnect();
      window.removeEventListener("resize", updatePosition);
      document.removeEventListener("scroll", updatePosition, true);
    };
  }, [showAssistance, showSignature, caret, text, completed]);

  useEffect(() => {
    if (showAssistance && options.length > 0) {
      document
        .getElementById(
          `${listId}-${Math.min(selectedOption, options.length - 1)}`
        )
        ?.scrollIntoView({ block: "nearest" });
    }
  }, [showAssistance, options.length, selectedOption, listId]);

  /**
   * Applies a completion's text edit and restores focus at its cursor offset.
   * @param option - Completion containing the replacement and cursor position.
   * @returns Nothing.
   */
  function applyCompletion(option: CompletionItem) {
    const editor = editorRef.current;
    if (
      !completed ||
      !editor ||
      editor.state.doc.toString() !== text ||
      editor.state.selection.main.from !== caret
    )
      return;
    const { edit } = option;
    const next = text.slice(0, edit.start) + edit.text + text.slice(edit.end);
    const tabstops = (edit.tabstops ?? []).map((tabstop) => ({
      ...tabstop,
      start: edit.start + tabstop.start,
      end: edit.start + tabstop.end
    }));
    const nextSnippet =
      tabstops.length > 0
        ? { tabstops, activeTabstop: 0, finalCursor: edit.cursor }
        : null;
    editVersionRef.current += 1;
    setCompletion(null);
    setText(next);
    setSnippet(nextSnippet);
    const firstTabstop = nextSnippet?.tabstops[0];
    setCaret(firstTabstop?.start ?? edit.cursor);
    setAnalysisError(null);
    setCommitError(null);
    setDismissed(false);
    setManual(false);
    setSelectedOption(0);
    setIsValid(validate(next));
    onDraftChange?.(next);
    requestAnimationFrame(() => {
      const editor = editorRef.current;
      if (!editor) {
        return;
      }
      editor.focus();
      if (firstTabstop) {
        editor.dispatch({
          selection: { anchor: firstTabstop.start, head: firstTabstop.end },
          scrollIntoView: true
        });
      } else {
        editor.dispatch({
          selection: { anchor: edit.cursor },
          scrollIntoView: true
        });
      }
    });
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
        setManual(false);
        setSelectedOption(0);
        onDraftChange?.(next);
        setIsValid(validate(next));
        setCommitError(null);
        setAnalysisError(null);
      }
      if (update.docChanged || update.selectionSet) {
        setCaret(update.state.selection.main.from);
      }
    },
    /**
     * Activates assistance when the editor gains focus.
     * @returns Nothing.
     */
    focus() {
      setFocused(true);
      setDismissed(false);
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
        setManual(true);
        setSelectedOption(0);
        return;
      }
      if (event.key === "Tab" && snippet) {
        event.preventDefault();
        const nextIndex = snippet.activeTabstop + (event.shiftKey ? -1 : 1);
        if (nextIndex < 0) {
          setSnippet(null);
          return;
        }
        if (nextIndex >= snippet.tabstops.length) {
          setSnippet(null);
          setCaret(snippet.finalCursor);
          requestAnimationFrame(() => {
            const editor = editorRef.current;
            if (editor) {
              editor.focus();
              editor.dispatch({
                selection: { anchor: snippet.finalCursor },
                scrollIntoView: true
              });
            }
          });
          return;
        }
        const nextTabstop = snippet.tabstops[nextIndex];
        setSnippet({ ...snippet, activeTabstop: nextIndex });
        selectSnippetTabstop(nextTabstop);
        return;
      }
      if (event.key === "Escape" && snippet) {
        event.preventDefault();
        event.stopPropagation();
        setSnippet(null);
        setDismissed(true);
        setManual(false);
        return;
      }
      if (
        showAssistance &&
        pendingCompletion &&
        ["ArrowDown", "ArrowUp", "PageDown", "PageUp", "Tab", "Enter"].includes(
          event.key
        )
      ) {
        event.preventDefault();
        return;
      }
      if (
        showAssistance &&
        options.length > 0 &&
        ["ArrowDown", "ArrowUp", "PageDown", "PageUp"].includes(event.key)
      ) {
        event.preventDefault();
        const direction =
          event.key === "ArrowDown" || event.key === "PageDown" ? 1 : -1;
        if (event.key === "PageDown" || event.key === "PageUp") {
          const list = document.getElementById(listId);
          const row = list?.firstElementChild;
          const pageSize = Math.max(
            1,
            Math.floor(
              (list?.clientHeight ?? 0) /
                (row?.getBoundingClientRect().height || 1)
            )
          );
          setSelectedOption((index) =>
            Math.max(
              0,
              Math.min(options.length - 1, index + direction * pageSize)
            )
          );
        } else {
          setSelectedOption(
            (index) => (index + direction + options.length) % options.length
          );
        }
        return;
      }
      if (
        showAssistance &&
        options.length > 0 &&
        (event.key === "Tab" || event.key === "Enter")
      ) {
        event.preventDefault();
        applyCompletion(options[Math.min(selectedOption, options.length - 1)]);
        return;
      }
      if (event.key === "Enter") {
        event.preventDefault();
        editorRef.current?.contentDOM.blur();
      }
      if (event.key === "Escape") {
        event.preventDefault();
        event.stopPropagation();
        if (showAssistance) {
          setDismissed(true);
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
        history(),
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
  }, [enabled, provider]);

  useLayoutEffect(() => {
    const editor = editorRef.current;
    if (!editor) return;
    editor.dispatch({
      effects: setDiagnosticDecorations.of(
        diagnosticOwner?.source === editor.state.doc.toString()
          ? diagnosticDecorations(
              diagnosticOwner.source,
              diagnosticRange?.from,
              diagnosticRange?.to
            )
          : Decoration.none
      )
    });
  }, [diagnosticOwner, diagnosticRange?.from, diagnosticRange?.to]);

  useLayoutEffect(() => {
    const editor = editorRef.current;
    if (!editor) {
      return;
    }
    const invalid =
      !isValid ||
      analysis?.status === "invalid" ||
      Boolean(
        mismatch || argumentMismatch || displayCompletion?.syntaxDiagnostic
      );
    editor.dispatch({
      effects: editorConfiguration.current.reconfigure([
        EditorState.readOnly.of(!enabled),
        EditorView.editable.of(enabled),
        EditorView.contentAttributes.of({
          "aria-label": ariaLabel,
          "aria-multiline": "false",
          "aria-autocomplete": "list",
          "aria-invalid": String(invalid),
          "aria-disabled": String(!enabled),
          ...(diagnostic ? { "aria-describedby": diagnosticId } : {}),
          ...(enabled ? {} : { tabindex: "-1" }),
          ...(showAssistance && options.length && !pendingCompletion
            ? {
                "aria-controls": listId,
                "aria-activedescendant": `${listId}-${Math.min(selectedOption, options.length - 1)}`
              }
            : {}),
          class: `${inputClassName ?? ""} ${styles.ExpressionInput} ${invalid ? styles.Invalid : ""}`,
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
    isValid,
    focused,
    analysis,
    mismatch,
    argumentMismatch,
    displayCompletion?.syntaxDiagnostic,
    showAssistance,
    pendingCompletion,
    options.length,
    listId,
    selectedOption,
    diagnostic,
    diagnosticId
  ]);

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
        {enabled && provider && (
          <div
            className={styles.Preview}
            role="status"
            aria-label="Expression preview"
            aria-busy={analysisPending}
          >
            {analysisError
              ? "Preview unavailable."
              : analysis
                ? (preview ?? "Preview unavailable.")
                : "Evaluating..."}
            {analysis && analysisPending ? " (updating...)" : ""}
          </div>
        )}
        {showSignature &&
          createPortal(
            <div
              ref={signatureRef}
              className={styles.SignatureHelp}
              style={signaturePosition}
              role="region"
              aria-label="Expression signature help"
            >
              {visibleSignatures.map((signature, index) => {
                const active =
                  signature.parameters[displayCompletion?.activeParameter ?? -1]
                    ?.label;
                return (
                  <div key={`${signature.label}-${index}`}>
                    {active ? (
                      <>
                        {signature.label.slice(0, active[0])}
                        <strong>
                          {signature.label.slice(active[0], active[1])}
                        </strong>
                        {signature.label.slice(active[1])}
                      </>
                    ) : (
                      signature.label
                    )}
                  </div>
                );
              })}
            </div>,
            document.body
          )}
        {showAssistance &&
          createPortal(
            <div
              ref={popupRef}
              className={styles.ExpressionDetails}
              style={{
                left: popupPosition.left,
                top: popupPosition.top,
                font: popupPosition.font
              }}
              role="region"
              aria-label="Expression completions"
              aria-busy={pendingCompletion}
            >
              <div className={styles.CompletionLayout}>
                {options.length > 0 && (
                  <div
                    id={listId}
                    role="listbox"
                    aria-label="Expression completions"
                  >
                    {options.map((option, index) => (
                      <button
                        type="button"
                        id={`${listId}-${index}`}
                        role="option"
                        disabled={pendingCompletion}
                        aria-label={option.label}
                        aria-describedby={`${listId}-${index}-kind ${listId}-${index}-detail`}
                        aria-selected={
                          !pendingCompletion &&
                          index === Math.min(selectedOption, options.length - 1)
                        }
                        key={option.label}
                        onMouseDown={(event) => event.preventDefault()}
                        onMouseMove={() => {
                          if (!pendingCompletion) setSelectedOption(index);
                        }}
                        onClick={() => applyCompletion(option)}
                      >
                        <span
                          id={`${listId}-${index}-kind`}
                          className={styles.CompletionKind}
                        >
                          {option.kind}
                        </span>
                        <span>{option.label}</span>
                        <span
                          id={`${listId}-${index}-detail`}
                          className={styles.CompletionType}
                        >
                          {option.detail}
                        </span>
                      </button>
                    ))}
                  </div>
                )}
                {selectedCompletion &&
                  selectedCompletion.signatures.length > 0 && (
                    <div
                      className={styles.CompletionDocumentation}
                      role="region"
                      aria-label="Selected completion signatures"
                    >
                      {selectedCompletion.signatures.map((signature) => (
                        <div key={signature}>{signature}</div>
                      ))}
                    </div>
                  )}
              </div>
              {pendingCompletion && (
                <div role="status">Updating suggestions...</div>
              )}
              {manual &&
                !pendingCompletion &&
                !completionError &&
                options.length === 0 && <div>No suggestions</div>}
            </div>,
            document.body
          )}
        {commitError && <span role="alert">{commitError}</span>}
      </div>
    </>
  );
}
