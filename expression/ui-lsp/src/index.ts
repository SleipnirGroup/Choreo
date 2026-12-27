import {
  formatExpressionAnalysis,
  type AssistanceProvider,
  type VariableDocumentCompletionProvider,
  type AnalysisResult
} from "@choreo/expression-ui";
import {
  type ScalarDimension,
  type ExpressionAnalysis,
  type ExpressionLanguageClient
} from "@choreo/expression-lsp";
import {
  completeExpression,
  completeDeclarationDocument,
  declarationTypeInlayHints,
  expressionInlayHints
} from "@choreo/expression-language";

/** Creates document completion from the service's current expression catalog. */
export function createVariableDocumentCompletionProvider(
  client: ExpressionLanguageClient
): VariableDocumentCompletionProvider {
  return {
    async complete(request, signal) {
      const catalog = await client.getCatalog(signal);
      signal.throwIfAborted();
      return completeDeclarationDocument(request, catalog);
    },
    async typeHints(source, signal) {
      const catalog = await client.getCatalog(signal);
      signal.throwIfAborted();
      return declarationTypeInlayHints(source, catalog);
    }
  };
}

/** Configuration for an editor's language-server assistance provider. */
export interface ExpressionProviderOptions {
  /** Client that owns the connection and expression context. */
  client: ExpressionLanguageClient;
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
 * Adapts a language client to an editor context.
 * @param options - Client, expectations, and optional formatter.
 * @returns An assistance provider bound to that editor context.
 */
export function createExpressionProvider({
  client,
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
    async complete(request, signal) {
      const catalog = await client.getCatalog(signal);
      signal.throwIfAborted();
      return completeExpression(
        {
          ...request,
          ...(expectedType
            ? {
                expected: {
                  name: expectedType,
                  ...(expectedDimension ? { dimension: expectedDimension } : {})
                }
              }
            : {})
        },
        catalog
      );
    },
    /**
     * Computes parameter hints locally using the current declarations.
     * @param expression - Draft expression.
     * @param signal - Aborts stale requests.
     * @returns Unambiguous parameter name hints.
     */
    async inlayHints(expression, signal) {
      const catalog = await client.getCatalog(signal);
      signal.throwIfAborted();
      return expressionInlayHints(expression, catalog);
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
        : formatExpressionAnalysis(
            analysis,
            expectedType,
            expectedDimension,
            expression
          );
    }
  };
}
