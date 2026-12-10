import { useEffect, useRef, useState, type RefObject } from "react";
import type {
  Completion,
  CompletionContext,
  CompletionResult as CodeMirrorCompletionResult
} from "@codemirror/autocomplete";
import { Decoration, EditorView } from "@codemirror/view";
import type {
  AnalysisResult,
  AssistanceProvider,
  CompletionItem,
  CompletionResult
} from "./types";
import { inlayDecorations, setInlayDecorations } from "./expressionDecorations";
import { selectDiagnostic } from "./expressionDiagnostic";

interface AssistanceOptions {
  text: string;
  value: string;
  enabled: boolean;
  provider?: AssistanceProvider;
  focused: boolean;
  caret: number;
  manual: boolean;
  dismissed: boolean;
  manualRef: RefObject<boolean>;
  editorRef: RefObject<EditorView | null>;
  applyCompletion: (
    editor: EditorView,
    item: CompletionItem,
    selected: Completion,
    source: string,
    cursor: number,
    provider: AssistanceProvider
  ) => void;
}

export function useExpressionAssistance({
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
}: AssistanceOptions) {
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
  const hintContext = useRef({ enabled, provider });
  hintContext.current = { enabled, provider };
  const completionRequestRef = useRef<{
    key: string;
    provider: AssistanceProvider;
    controller: AbortController;
    promise: Promise<CompletionResult>;
  } | null>(null);
  const completionSourceRef =
    useRef<
      (context: CompletionContext) => Promise<CodeMirrorCompletionResult | null>
    >(null);
  const editing = focused && text !== value;
  const assistanceActive = focused && (editing || manual);
  const completionKey = JSON.stringify({
    expression: text,
    cursor: Math.min(caret, text.length),
    manual
  });
  function requestCompletion(
    currentProvider: AssistanceProvider,
    expression: string,
    cursor: number,
    isManual: boolean
  ) {
    const key = JSON.stringify({ expression, cursor, manual: isManual });
    const previous = completionRequestRef.current;
    if (previous?.key === key && previous.provider === currentProvider) {
      return previous.promise;
    }
    previous?.controller.abort();
    const controller = new AbortController();
    const promise = Promise.resolve().then(() => {
      controller.signal.throwIfAborted();
      return currentProvider.complete(
        { expression, cursor, manual: isManual },
        controller.signal
      );
    });
    completionRequestRef.current = {
      key,
      provider: currentProvider,
      controller,
      promise
    };
    return promise;
  }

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
    const request = {
      expression: text,
      cursor: Math.min(caret, text.length),
      manual
    };
    function current() {
      const editor = editorRef.current;
      return (
        active &&
        hintContext.current.enabled &&
        hintContext.current.provider === provider &&
        manualRef.current === request.manual &&
        editor?.state.doc.toString() === request.expression &&
        editor.state.selection.main.from === request.cursor
      );
    }
    const timer = window.setTimeout(() => {
      if (!current()) return;
      requestCompletion(
        provider,
        request.expression,
        request.cursor,
        request.manual
      ).then(
        (result) => {
          if (current()) {
            setCompletion({
              key: completionKey,
              source: text,
              provider,
              result
            });
          }
        },
        (error: unknown) => {
          if (current()) {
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
      window.clearTimeout(timer);
      const current = completionRequestRef.current;
      if (current?.key === completionKey && current.provider === provider) {
        current.controller.abort();
        completionRequestRef.current = null;
      }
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
  const displayCompletion = completed ?? retainedCompletion;
  const diagnosticCompletion =
    completion?.source === text ? displayCompletion : null;
  const visibleSignatures = displayCompletion?.signatures ?? [];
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
      ? diagnosticCompletion?.argumentDiagnostic
      : undefined;
  const preview = analysis?.preview;
  const mismatch = analysis?.mismatch;
  const selectedDiagnostic = selectDiagnostic({
    analysis,
    analysisSource: analysisState?.source,
    completion: displayCompletion,
    completionSource: completion?.source,
    diagnosticCompletion,
    argumentMismatch,
    errors: [analysisError, completionError, hintError]
  });
  const diagnostic = selectedDiagnostic?.message;
  const showSignature = focused && !dismissed && visibleSignatures.length > 0;

  completionSourceRef.current = async (context) => {
    const sourceProvider = provider;
    const source = context.state.doc.toString();
    const isManual = manualRef.current;
    if (
      !enabled ||
      !sourceProvider ||
      !context.view?.hasFocus ||
      context.view.state.doc.toString() !== source ||
      context.view.state.selection.main.from !== context.pos ||
      (!isManual && source === value)
    ) {
      return null;
    }
    try {
      const result = await requestCompletion(
        sourceProvider,
        source,
        context.pos,
        isManual
      );
      if (context.aborted) return null;
      return {
        from: context.pos,
        filter: false,
        options: result.items.map((item) => ({
          label: item.label,
          displayLabel: item.signatures.length
            ? item.signatures.join("\n")
            : item.label,
          detailText: item.signatures.length ? "" : item.detail,
          apply: (view: EditorView, selected: Completion) =>
            applyCompletion(
              view,
              item,
              selected,
              source,
              context.pos,
              sourceProvider
            )
        }))
      };
    } catch (error: unknown) {
      if (
        !context.aborted &&
        hintContext.current.enabled &&
        hintContext.current.provider === sourceProvider &&
        manualRef.current === isManual &&
        context.view?.state.doc.toString() === source &&
        context.view.state.selection.main.from === context.pos
      ) {
        setCompletion(null);
        setCompletionError(
          error instanceof Error ? error.message : String(error)
        );
      }
      return null;
    }
  };

  return {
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
    preview,
    mismatch,
    selectedDiagnostic,
    diagnostic,
    showSignature,
    analysisError
  };
}
