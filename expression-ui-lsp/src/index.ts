import {
  formatExpressionAnalysis,
  type AssistanceProvider,
  type AnalysisResult
} from "@choreo/expression-ui";
import {
  type ScalarDimension,
  type ExpressionAnalysis,
  type ExpressionLanguageClient
} from "@choreo/expression-lsp";

/** Configuration for an editor's language-server assistance provider. */
export interface ExpressionProviderOptions {
  /** Client that owns the connection and expression context. */
  client: ExpressionLanguageClient;
  /** Stable document URI for this editor context. */
  uri: string;
  /** Expected preview type, used for completion and mismatch diagnostics. */
  expectedType?: string;
  /** Expected quantity dimensions as base-unit exponent pairs. */
  expectedDimension?: ScalarDimension;
  /**
   * Replaces the default preview and diagnostic formatting.
   * @param analysis - Language-server analysis to format.
   * @returns Display-ready analysis for the editor.
   */
  formatAnalysis?: (analysis: ExpressionAnalysis) => AnalysisResult;
}

/**
 * Adapts a language client to an editor context and closes its document when
 * the provider is closed.
 * @param options - Client, document URI, expectations, and optional formatter.
 * @returns An assistance provider bound to that editor context.
 */
export function createExpressionProvider({
  client,
  uri,
  expectedType,
  expectedDimension,
  formatAnalysis
}: ExpressionProviderOptions): AssistanceProvider {
  return {
    /**
     * Requests completion using this context's expected type and dimension.
     * @param request - Expression, caret position, and completion trigger.
     * @param signal - Aborts the request when it becomes stale.
     * @returns A promise for completion items and signature help.
     */
    complete(request, signal) {
      return client.complete(
        uri,
        { ...request, expectedType, expectedDimension },
        signal
      );
    },
    /**
     * Analyzes the draft and formats the result for the editor.
     * @param expression - Draft expression to analyze.
     * @param signal - Aborts the request when it becomes stale.
     * @returns A promise for the formatted analysis.
     */
    async analyze(expression, signal) {
      const analysis = await client.analyze(expression, signal);
      return formatAnalysis
        ? formatAnalysis(analysis)
        : formatExpressionAnalysis(analysis, expectedType, expectedDimension);
    },
    /**
     * Closes this provider's language-server document.
     * @returns Nothing.
     */
    close() {
      client.closeDocument(uri);
    }
  };
}
