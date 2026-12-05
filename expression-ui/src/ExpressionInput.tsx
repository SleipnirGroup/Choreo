import {
  useEffect,
  useId,
  useLayoutEffect,
  useRef,
  useState,
  type ReactNode
} from "react";
import { createPortal } from "react-dom";
import type {
  AnalysisResult,
  AssistanceProvider,
  CompletionItem,
  CompletionResult
} from "./types";
import styles from "./ExpressionInput.module.css";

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
  /** Additional CSS class applied to the input. */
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
  const [analysis, setAnalysis] = useState<AnalysisResult | null>(null);
  const [analysisError, setAnalysisError] = useState<string | null>(null);
  const [completion, setCompletion] = useState<{
    key: string;
    provider: AssistanceProvider;
    result: CompletionResult;
  } | null>(null);
  const [completionError, setCompletionError] = useState<string | null>(null);
  const [dismissed, setDismissed] = useState(false);
  const [manual, setManual] = useState(false);
  const [selectedOption, setSelectedOption] = useState(0);
  const [snippet, setSnippet] = useState<SnippetSession | null>(null);
  const [popupPosition, setPopupPosition] = useState({
    left: 0,
    top: 0,
    font: ""
  });
  const inputRef = useRef<HTMLInputElement | null>(null);
  const popupRef = useRef<HTMLDivElement | null>(null);
  const listId = useId();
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
    setAnalysis(null);
    setSnippet(null);
  }, [value]);

  useEffect(() => {
    setAnalysis(null);
    setAnalysisError(null);
    if (!editing || !enabled || !provider) {
      return;
    }
    let active = true;
    const controller = new AbortController();
    const version = editVersionRef.current;
    const timer = window.setTimeout(() => {
      provider.analyze(text, controller.signal).then(
        (result) => {
          if (active && version === editVersionRef.current) {
            setAnalysis(result);
            setAnalysisError(null);
          }
        },
        (error: unknown) => {
          if (active && version === editVersionRef.current) {
            setAnalysis(null);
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
  }, [editing, enabled, provider, text]);

  useEffect(() => {
    setCompletion(null);
    setCompletionError(null);
    if (!assistanceActive || !enabled || !provider) {
      return;
    }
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
              provider,
              result
            });
          }
        },
        (error: unknown) => {
          if (active) {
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
  }, [assistanceActive, enabled, completionKey, provider]);

  useEffect(() => {
    return () => {
      provider?.close();
    };
  }, [provider]);

  const completed =
    assistanceActive &&
    completion?.key === completionKey &&
    completion.provider === provider
      ? completion.result
      : null;
  const options = completed?.items ?? [];
  const visibleSignatures = completed?.signatures ?? [];
  const selectedCompletion =
    options[Math.min(selectedOption, options.length - 1)];
  const argumentMismatch =
    analysis?.status !== "valid" ? completed?.argumentDiagnostic : undefined;
  const preview = editing ? analysis?.preview : undefined;
  const mismatch = editing ? analysis?.mismatch : undefined;
  const diagnostic =
    analysisError ??
    completionError ??
    argumentMismatch ??
    mismatch ??
    (editing ? analysis?.diagnostic : undefined) ??
    completed?.syntaxDiagnostic;
  const showAssistance =
    focused &&
    !dismissed &&
    Boolean(
      diagnostic ||
      preview ||
      options.length ||
      visibleSignatures.length ||
      manual
    );

  /**
   * Checks the editor's minimum requirement that a draft is not empty.
   * @param source - Draft text to validate.
   * @returns True if the trimmed draft contains text.
   */
  function validate(source: string): boolean {
    return source.trim().length > 0;
  }

  /**
   * Restores the controlled value and submits a changed, nonempty draft.
   * @returns A promise that resolves after the commit attempt.
   */
  async function commit() {
    const draft = text.trim();
    const version = ++editVersionRef.current;
    setText(value);
    onDraftChange?.(value);
    setIsValid(true);
    setAnalysis(null);
    setAnalysisError(null);
    setCommitError(null);
    if (!validate(draft)) {
      setCommitError("Expression cannot be empty.");
      return;
    }
    if (draft !== value) {
      try {
        const result = await onCommit(draft);
        if (result === false && version === editVersionRef.current) {
          setCommitError("Expression was not saved.");
        }
      } catch (error) {
        if (version === editVersionRef.current) {
          setCommitError(
            error instanceof Error ? error.message : String(error)
          );
        }
      }
    }
  }

  useLayoutEffect(() => {
    const input = inputRef.current;
    const popup = popupRef.current;
    if (!showAssistance || !input || !popup) {
      return;
    }
    /**
     * Positions the assistance popup near the caret within the viewport.
     * @returns Nothing.
     */
    function updatePosition() {
      if (!input || !popup) {
        return;
      }
      const inputRect = input.getBoundingClientRect();
      const inputStyle = getComputedStyle(input);
      const measure = document.createElement("span");
      measure.style.cssText =
        "position:fixed;visibility:hidden;white-space:pre;pointer-events:none";
      measure.style.font = inputStyle.font;
      measure.style.letterSpacing = inputStyle.letterSpacing;
      measure.textContent = input.value.slice(0, input.selectionStart ?? 0);
      document.body.appendChild(measure);
      const prefixWidth = measure.getBoundingClientRect().width;
      measure.remove();
      const caretX = Math.max(
        inputRect.left,
        Math.min(
          inputRect.right,
          inputRect.left +
            input.clientLeft +
            parseFloat(inputStyle.paddingLeft) +
            prefixWidth -
            input.scrollLeft
        )
      );
      const popupRect = popup.getBoundingClientRect();
      const margin = 8;
      const gap = 4;
      const left = Math.max(
        margin,
        Math.min(caretX, window.innerWidth - popupRect.width - margin)
      );
      const below = inputRect.bottom + gap;
      const top =
        below + popupRect.height <= window.innerHeight - margin
          ? below
          : Math.max(margin, inputRect.top - popupRect.height - gap);
      const font = inputStyle.font;
      setPopupPosition((previous) =>
        previous.left === left && previous.top === top && previous.font === font
          ? previous
          : { left, top, font }
      );
    }
    updatePosition();
    const observer = new ResizeObserver(updatePosition);
    observer.observe(input);
    observer.observe(popup);
    window.addEventListener("resize", updatePosition);
    document.addEventListener("scroll", updatePosition, true);
    return () => {
      observer.disconnect();
      window.removeEventListener("resize", updatePosition);
      document.removeEventListener("scroll", updatePosition, true);
    };
  }, [showAssistance, caret, text, analysis, diagnostic, completed]);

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
    setText(next);
    setSnippet(nextSnippet);
    const firstTabstop = nextSnippet?.tabstops[0];
    setCaret(firstTabstop?.start ?? edit.cursor);
    setAnalysis(null);
    setAnalysisError(null);
    setCommitError(null);
    setDismissed(false);
    setManual(false);
    setSelectedOption(0);
    setIsValid(validate(next));
    onDraftChange?.(next);
    requestAnimationFrame(() => {
      inputRef.current?.focus();
      if (firstTabstop) {
        inputRef.current?.setSelectionRange(
          firstTabstop.start,
          firstTabstop.end
        );
      } else {
        inputRef.current?.setSelectionRange(edit.cursor, edit.cursor);
      }
    });
  }

  function selectSnippetTabstop(tabstop: SnippetTabstop) {
    setCaret(tabstop.start);
    requestAnimationFrame(() => {
      inputRef.current?.focus();
      inputRef.current?.setSelectionRange(tabstop.start, tabstop.end);
    });
  }

  return (
    <>
      {label}
      <div className={styles.ExpressionControl}>
        <input
          ref={inputRef}
          aria-label={ariaLabel}
          aria-autocomplete="list"
          aria-controls={showAssistance && options.length ? listId : undefined}
          aria-activedescendant={
            showAssistance && options.length
              ? `${listId}-${Math.min(selectedOption, options.length - 1)}`
              : undefined
          }
          aria-invalid={
            !isValid ||
            (focused &&
              (analysis?.status === "invalid" ||
                Boolean(mismatch || argumentMismatch)))
          }
          type="text"
          className={`${inputClassName ?? ""} ${styles.ExpressionInput} ${isValid && (!focused || (analysis?.status !== "invalid" && !mismatch && !argumentMismatch)) ? "" : styles.Invalid}`}
          disabled={!enabled}
          value={text}
          autoComplete="off"
          autoCorrect="off"
          autoCapitalize="off"
          spellCheck={false}
          onChange={(event) => {
            const next = event.target.value;
            editVersionRef.current += 1;
            setText(next);
            setSnippet((current) =>
              current ? adjustSnippetForEdit(current, text, next) : null
            );
            setDismissed(false);
            setManual(false);
            setSelectedOption(0);
            setCaret(event.target.selectionStart ?? next.length);
            onDraftChange?.(next);
            setIsValid(validate(next));
            setCommitError(null);
            setAnalysis(null);
            setAnalysisError(null);
          }}
          onFocus={(event) => {
            setFocused(true);
            setDismissed(false);
            setManual(false);
            setCaret(event.currentTarget.selectionStart ?? text.length);
          }}
          onSelect={(event) =>
            setCaret(event.currentTarget.selectionStart ?? text.length)
          }
          onBlur={() => {
            setFocused(false);
            setSnippet(null);
            if (cancelBlurRef.current) {
              cancelBlurRef.current = false;
            } else {
              void commit();
            }
          }}
          onKeyDown={(event) => {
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
              const nextIndex =
                snippet.activeTabstop + (event.shiftKey ? -1 : 1);
              if (nextIndex < 0) {
                setSnippet(null);
                return;
              }
              if (nextIndex >= snippet.tabstops.length) {
                setSnippet(null);
                setCaret(snippet.finalCursor);
                requestAnimationFrame(() => {
                  inputRef.current?.focus();
                  inputRef.current?.setSelectionRange(
                    snippet.finalCursor,
                    snippet.finalCursor
                  );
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
                  (index) =>
                    (index + direction + options.length) % options.length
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
              applyCompletion(
                options[Math.min(selectedOption, options.length - 1)]
              );
              return;
            }
            if (event.key === "Enter") {
              inputRef.current?.blur();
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
              setAnalysis(null);
              setAnalysisError(null);
              inputRef.current?.blur();
            }
          }}
          onClick={(event) => event.stopPropagation()}
        />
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
              aria-label="Expression assistance"
            >
              {diagnostic && <div role="alert">{diagnostic}</div>}
              {preview && <div>{preview}</div>}
              {visibleSignatures.map((signature, index) => {
                const active =
                  signature.parameters[completed?.activeParameter ?? -1]?.label;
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
                      aria-label={option.label}
                      aria-describedby={`${listId}-${index}-kind ${listId}-${index}-detail`}
                      aria-selected={
                        index === Math.min(selectedOption, options.length - 1)
                      }
                      key={option.label}
                      onMouseDown={(event) => event.preventDefault()}
                      onMouseMove={() => setSelectedOption(index)}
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
              {manual &&
                options.length === 0 &&
                visibleSignatures.length === 0 &&
                !diagnostic &&
                !preview && <div>No suggestions</div>}
            </div>,
            document.body
          )}
        {commitError && <span role="alert">{commitError}</span>}
      </div>
    </>
  );
}
