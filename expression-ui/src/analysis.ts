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
 * Formats an expression analysis and any type or dimension mismatch.
 * @param analysis - Evaluation result to display.
 * @param expectedType - Optional required preview type.
 * @param expectedDimension - Optional required quantity dimensions.
 * @returns Display-ready preview and diagnostics.
 */
export function formatExpressionAnalysis(
  analysis: ExpressionAnalysis,
  expectedType?: string,
  expectedDimension?: ScalarDimension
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
  return {
    status: analysis.status,
    diagnostic: analysis.diagnostic?.message,
    mismatch,
    preview: previewLabel
  };
}
