import type { Expr, Pose2d } from "@choreo/document";
import type { ExpressionLanguageClient } from "@choreo/expression-lsp";

export async function analyzeWaypointPose(
  client: ExpressionLanguageClient,
  source: string,
  signal: AbortSignal
): Promise<{ pose: Pose2d } | { error: string }> {
  const analysis = await client.analyze(source, signal);
  const value = analysis.preview?.value;
  if (
    analysis.status !== "valid" ||
    analysis.preview?.type !== "Pose" ||
    !value ||
    typeof value !== "object" ||
    !("translation" in value) ||
    !("rotation" in value) ||
    !value.translation ||
    typeof value.translation !== "object" ||
    !("x" in value.translation) ||
    !("y" in value.translation) ||
    !value.rotation ||
    typeof value.rotation !== "object" ||
    !("radians" in value.rotation) ||
    typeof value.translation.x !== "number" ||
    typeof value.translation.y !== "number" ||
    typeof value.rotation.radians !== "number" ||
    !Number.isFinite(value.translation.x) ||
    !Number.isFinite(value.translation.y) ||
    !Number.isFinite(value.rotation.radians)
  ) {
    return {
      error:
        analysis.diagnostic?.message ??
        "Waypoint expression does not evaluate to a Pose."
    };
  }
  return {
    pose: {
      translation: { x: value.translation.x, y: value.translation.y },
      rotation: { radians: value.rotation.radians }
    }
  };
}

export async function rewriteWaypointPose(
  client: ExpressionLanguageClient,
  geometry: Awaited<
    ReturnType<ExpressionLanguageClient["analyzeGeometryHandles"]>
  >,
  edits: Parameters<ExpressionLanguageClient["editGeometryHandle"]>[1],
  isCurrent: () => boolean
): Promise<{
  pose: Expr<Pose2d>;
  geometry: Awaited<
    ReturnType<ExpressionLanguageClient["analyzeGeometryHandles"]>
  >;
}> {
  if (!isCurrent()) {
    throw new Error(
      "The waypoint expression changed before the geometry edit."
    );
  }
  const abort = new AbortController();
  const rewritten = await client.editGeometryHandle(
    geometry.handleId,
    edits,
    abort.signal
  );
  if (!isCurrent()) {
    throw new Error(
      "The waypoint expression changed during the geometry edit."
    );
  }
  const refreshed = await client.analyzeGeometryHandles(
    rewritten,
    abort.signal
  );
  if (!isCurrent() || refreshed.type !== "Pose") {
    throw new Error(
      "The waypoint expression changed during the geometry edit."
    );
  }
  const component = (id: string) => {
    const value = refreshed.components.find((item) => item.id === id)?.value;
    if (value === undefined || !Number.isFinite(value)) {
      throw new Error(`Missing waypoint component ${id}.`);
    }
    return value;
  };
  return {
    pose: {
      exp: rewritten,
      val: {
        translation: { x: component("x"), y: component("y") },
        rotation: { radians: component("heading") }
      }
    },
    geometry: refreshed
  };
}
