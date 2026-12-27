import { dimensionsEqual, type ExpressionLanguageClient } from "@choreo/expression-lsp";

export async function analyzeMarkerOffset(
  client: ExpressionLanguageClient,
  source: string,
  signal: AbortSignal
): Promise<{ value: number } | { error: string }> {
  const analysis = await client.analyze(source, signal);
  const preview = analysis.preview;
  if (
    analysis.status !== "valid" ||
    preview?.type !== "Quantity" ||
    typeof preview.value !== "number" ||
    !Number.isFinite(preview.value) ||
    !preview.dimension ||
    !dimensionsEqual(preview.dimension, { second: 1 })
  ) {
    return {
      error: analysis.diagnostic?.message ?? "Offset must evaluate to a time."
    };
  }
  return { value: preview.value };
}

export function markerOffsetError(error: string, cached: number | null): string {
  return `${error} ${
    cached === null
      ? "The marker is skipped until a valid offset is available."
      : "Playback uses the last valid offset."
  }`;
}
