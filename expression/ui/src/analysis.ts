import { dimensionsEqual } from "@choreo/expression-types";
import type {
  ExpressionAnalysis,
  ScalarDimension
} from "@choreo/expression-types";
import type { AnalysisResult } from "./types";

/**
 * Formats nonzero base-unit exponents for an expression preview.
 * @param dimension - Base-unit names mapped to integer exponents.
 * @returns A unit label, or "dimensionless" when all exponents are zero.
 */
function dimensionLabel(dimension: ScalarDimension): string {
  const parts = Object.entries(dimension)
    .filter(([, exponent]) => exponent !== 0)
    .map(([unit, exponent]) => (exponent === 1 ? unit : `${unit}^${exponent}`));
  return parts.length ? parts.join(" ") : "dimensionless";
}

/**
 * Converts a UTF-8 byte boundary to a UTF-16 source position.
 * @param source - Expression text.
 * @param byteOffset - Byte offset reported by the native service.
 * @returns The UTF-16 offset, or undefined if the offset is not a boundary.
 */
function utf16Offset(source: string, byteOffset: number): number | undefined {
  if (!Number.isInteger(byteOffset) || byteOffset < 0) return undefined;
  let bytes = 0;
  let position = 0;
  const encoder = new TextEncoder();
  for (const character of source) {
    if (bytes >= byteOffset) break;
    bytes += encoder.encode(character).length;
    position += character.length;
  }
  return bytes === byteOffset ? position : undefined;
}

/**
 * Formats an expression analysis and any type or dimension mismatch.
 * @param analysis - Evaluation result to display.
 * @param expectedType - Optional required preview type.
 * @param expectedDimension - Optional required quantity dimensions.
 * @param source - Source expression, for converting native byte offsets.
 * @returns Display-ready preview and diagnostics.
 */
export function formatExpressionAnalysis(
  analysis: ExpressionAnalysis,
  expectedType?: string,
  expectedDimension?: ScalarDimension,
  source?: string
): AnalysisResult {
  const preview = analysis.preview;
  const dimension = preview?.dimension;
  let mismatch: string | undefined;
  if (preview && expectedType && preview.type !== expectedType) {
    mismatch = `Expected ${expectedType}, but this expression produces ${preview.type}.`;
  } else if (
    preview?.type === "Quantity" &&
    expectedDimension &&
    dimension &&
    !dimensionsEqual(expectedDimension, dimension)
  ) {
    mismatch = `Expected ${dimensionLabel(expectedDimension)}, but this expression produces ${dimensionLabel(dimension)}.`;
  }
  let previewLabel: string | undefined;
  if (preview) {
    let typeLabel = preview.type;
    if (dimension) {
      typeLabel += `, ${dimensionLabel(dimension)}`;
    }
    previewLabel = `Preview (${typeLabel}): ${JSON.stringify(preview.value)}`;
  }
  const byteOffset = analysis.diagnostic?.offset;
  const byteEndOffset = analysis.diagnostic?.endOffset;
  const diagnosticOffset =
    source !== undefined && byteOffset !== undefined
      ? utf16Offset(source, byteOffset)
      : undefined;
  const diagnosticEndOffset =
    source !== undefined && byteEndOffset !== undefined
      ? utf16Offset(source, byteEndOffset)
      : undefined;
  return {
    status: analysis.status,
    diagnostic: analysis.diagnostic?.message,
    ...(analysis.diagnostic
      ? { diagnosticKind: analysis.diagnostic.kind }
      : {}),
    ...(diagnosticOffset === undefined ? {} : { diagnosticOffset }),
    ...(diagnosticEndOffset === undefined ? {} : { diagnosticEndOffset }),
    mismatch,
    preview: previewLabel
  };
}
