import { useEffect } from "react";
import { observer } from "mobx-react";
import { isAlive } from "mobx-state-tree";
import {
  decodeProgressSamples,
  sameGenerationInputs
} from "@choreo/document-service";
import { toast } from "react-toastify";
import { doc, genJavaFiles, projectSession } from "./DocumentManager";
import { useExpressions } from "./ExpressionContext";

type GenerationContext = ReturnType<typeof useExpressions>;
let context: GenerationContext | null = null;
const freshnessRequests = new Map<string, AbortController>();

export function cancelTrajectoryFreshness(uuid: string): void {
  freshnessRequests.get(uuid)?.abort();
  freshnessRequests.delete(uuid);
}

export function currentExpressions(): GenerationContext | null {
  return context;
}

export const GenerationIntegration = observer(function GenerationIntegration() {
  const expressions = useExpressions();
  useEffect(() => {
    context = expressions;
    for (const path of doc.pathlist.paths.values()) {
      void checkTrajectoryFreshness(path.uuid);
    }
    return () => {
      if (context === expressions) {
        context = null;
        for (const abort of freshnessRequests.values()) abort.abort();
        freshnessRequests.clear();
      }
    };
  }, [expressions]);
  const sessionRevision = doc.sessionRevision;
  useEffect(() => {
    if (!expressions.published || !projectSession.currentLocation) return;
    void genJavaFiles().catch((error: unknown) =>
      toast.error(`Java code generation failed: ${String(error)}`)
    );
  }, [
    expressions.published,
    expressions.documentClient,
    expressions.variablesRevision,
    sessionRevision
  ]);
  return null;
});

export async function checkTrajectoryFreshness(uuid: string): Promise<void> {
  cancelTrajectoryFreshness(uuid);
  const path = doc.pathlist.paths.get(uuid);
  if (!path) return;
  const expressions = context;
  const file = structuredClone(path.file);
  path.ui.setUpToDate(false);
  if (
    !file.output ||
    !file.snapshot ||
    !file.config ||
    !expressions?.published ||
    !expressions.documentClient
  ) {
    return;
  }
  const revision = doc.variablesRevision;
  const session = doc.sessionRevision;
  const fingerprint = JSON.stringify(file);
  const abort = new AbortController();
  freshnessRequests.set(uuid, abort);
  try {
    const evaluated = await expressions.documentClient.evaluateMotion(
      file,
      abort.signal
    );
    if (
      abort.signal.aborted ||
      !isAlive(path) ||
      context !== expressions ||
      doc.sessionRevision !== session ||
      !expressions.isCurrent(revision) ||
      JSON.stringify(path.file) !== fingerprint
    ) {
      return;
    }
    path.ui.setUpToDate(
      sameGenerationInputs(
        {
          config: file.config,
          trajectory: { ...file, params: file.snapshot }
        },
        evaluated
      )
    );
  } catch (error) {
    if (!abort.signal.aborted) {
      console.warn("Trajectory freshness unavailable", error);
    }
  } finally {
    if (freshnessRequests.get(uuid) === abort) freshnessRequests.delete(uuid);
  }
}

export async function generateTrajectory(uuid: string): Promise<void> {
  if (projectSession.isTransitioning) {
    throw new Error("Cannot generate while changing projects");
  }
  const generator = context?.generator;
  if (!generator || !context?.published) {
    throw new Error("A valid current expression context is required");
  }
  const path = doc.pathlist.paths.get(uuid);
  if (!path) throw new Error("Trajectory no longer exists");
  if (path.ui.generating) throw new Error("Trajectory is already generating");
  path.ui.setGenerating(true);
  path.ui.setIterationNumber(0);
  try {
    await generator.generate(uuid, (message) => {
      if (!isAlive(path)) return;
      if (message.event === "incompleteTrajectory") {
        try {
          const decoded = decodeProgressSamples(message);
          path.ui.setInProgressTrajectory(decoded.samples);
          path.ui.setIterationNumber(path.ui.generationIterationNumber + 1);
        } catch (error) {
          toast.error(
            `Invalid generation progress: ${error instanceof Error ? error.message : String(error)}`
          );
        }
      } else if (message.event === "error") {
        toast.error(message.payload.message);
      }
    });
  } finally {
    if (isAlive(path)) {
      path.ui.setGenerating(false);
      path.ui.setInProgressTrajectory([]);
    }
  }
}

export async function cancelTrajectoryGeneration(uuid: string) {
  const generator = context?.generator;
  if (!generator) throw new Error("Expression service unavailable");
  await generator.cancel(uuid);
}
