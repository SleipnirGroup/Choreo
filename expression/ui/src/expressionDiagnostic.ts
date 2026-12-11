import type { AnalysisResult, CompletionResult } from "./types";

type DiagnosticRange = { from?: number; to?: number };

export interface SelectedDiagnostic {
  kind: "error" | "argument" | "mismatch" | "analysis" | "syntax";
  message: string;
  source?: string;
  range?: DiagnosticRange;
}

export function selectDiagnostic({
  analysis,
  analysisSource,
  completion,
  completionSource,
  diagnosticCompletion,
  argumentMismatch,
  errors
}: {
  analysis: AnalysisResult | null;
  analysisSource?: string;
  completion: CompletionResult | null;
  completionSource?: string;
  diagnosticCompletion: CompletionResult | null;
  argumentMismatch?: string;
  errors: (string | null)[];
}): SelectedDiagnostic | null {
  const error = errors.find((item) => item !== null);
  if (error !== undefined && error !== null) {
    return { kind: "error", message: error };
  }
  if (argumentMismatch !== undefined) {
    return {
      kind: "argument",
      message: argumentMismatch,
      source: completionSource,
      range: diagnosticCompletion?.argumentDiagnosticRange
    };
  }
  if (analysis?.mismatch !== undefined) {
    return { kind: "mismatch", message: analysis.mismatch };
  }
  if (analysis?.diagnostic !== undefined) {
    const from = completion?.syntaxDiagnosticOffset;
    const to = completion?.syntaxDiagnosticEndOffset;
    const localRange =
      from !== undefined &&
      to !== undefined &&
      to > from &&
      completionSource === analysisSource
        ? { from, to }
        : undefined;
    const useLocalRange =
      analysis.diagnosticEndOffset === undefined &&
      localRange &&
      (analysis.diagnosticOffset === localRange.from ||
        (analysis.diagnosticKind === "syntax" &&
          completion?.syntaxDiagnosticKind === "unterminated-string" &&
          analysis.diagnosticOffset === localRange.to));
    return {
      kind: "analysis",
      message: analysis.diagnostic,
      source: analysisSource,
      range: useLocalRange
        ? localRange
        : {
            from: analysis.diagnosticOffset,
            to: analysis.diagnosticEndOffset
          }
    };
  }
  if (diagnosticCompletion?.syntaxDiagnostic !== undefined) {
    return {
      kind: "syntax",
      message: diagnosticCompletion.syntaxDiagnostic,
      source: completionSource,
      range: {
        from: diagnosticCompletion.syntaxDiagnosticOffset,
        to: diagnosticCompletion.syntaxDiagnosticEndOffset
      }
    };
  }
  return null;
}
