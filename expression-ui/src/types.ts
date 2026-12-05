import type {
  CompletionRequest,
  CompletionResult
} from "@choreo/expression-types";
export type {
  CompletionItem,
  CompletionRequest,
  CompletionResult
} from "@choreo/expression-types";

/** Display-ready analysis of an expression draft. */
export interface AnalysisResult {
  /** Whether the draft evaluates successfully, is incomplete, or is invalid. */
  status: "valid" | "incomplete" | "invalid";
  /** Formatted value and type, when a preview is available. */
  preview?: string;
  /** Evaluation or syntax diagnostic, if any. */
  diagnostic?: string;
  /** Type or dimension mismatch against the editor's expected value. */
  mismatch?: string;
}

/**
 * Supplies assistance for one editor context.
 * Keep the provider stable until its context changes; replacing it invalidates
 * pending results.
 */
export interface AssistanceProvider {
  /**
   * Requests completion and signature help for the current draft and caret.
   * @param request - Draft text, caret position, and completion trigger.
   * @param signal - Aborts a request that is no longer needed.
   * @returns A promise for completion items and signature help.
   */
  complete(
    request: CompletionRequest,
    signal: AbortSignal
  ): Promise<CompletionResult>;
  /**
   * Analyzes a draft.
   * @param expression - Draft expression to analyze.
   * @param signal - Aborts a request that is no longer needed.
   * @returns A promise for the display-ready analysis.
   */
  analyze(expression: string, signal: AbortSignal): Promise<AnalysisResult>;
  /**
   * Closes the editor context and releases its provider-side resources.
   * @returns Nothing.
   */
  close(): void;
}
