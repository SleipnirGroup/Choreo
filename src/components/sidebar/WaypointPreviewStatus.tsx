import { observer } from "mobx-react";
import { isAlive } from "mobx-state-tree";
import { useEffect, useRef, useState } from "react";
import { useExpressions } from "../../document/ExpressionContext";
import type { IHolonomicWaypointStore } from "../../document/HolonomicWaypointStore";
import { analyzeWaypointPose } from "../../document/waypointPose";

export default observer(function WaypointPreviewStatus({
  waypoint
}: {
  waypoint: IHolonomicWaypointStore;
}) {
  const expression = useExpressions();
  const source = waypoint.pose.exp;
  const revision = expression.variablesRevision;
  const current = useRef(expression);
  current.current = expression;
  const [error, setError] = useState<{
    source: string;
    revision: number;
    message: string;
  }>();

  useEffect(() => {
    const client = expression.client;
    if (!client || !expression.published) return;
    const abort = new AbortController();
    const isCurrent = () =>
      !abort.signal.aborted &&
      isAlive(waypoint) &&
      waypoint.pose.exp === source &&
      current.current.client === client &&
      current.current.isCurrent(revision);
    void analyzeWaypointPose(client, source, abort.signal).then(
      (result) => {
        if (!isCurrent()) return;
        if ("error" in result) {
          setError({ source, revision, message: result.error });
          return;
        }
        try {
          waypoint.cachePose(source, result.pose);
          setError(undefined);
        } catch (reason) {
          setError({
            source,
            revision,
            message: reason instanceof Error ? reason.message : String(reason)
          });
        }
      },
      (reason: unknown) => {
        if (isCurrent()) {
          setError({
            source,
            revision,
            message: reason instanceof Error ? reason.message : String(reason)
          });
        }
      }
    );
    return () => abort.abort();
  }, [expression.client, expression.published, revision, source, waypoint]);

  return error?.source === source && error.revision === revision ? (
    <span role="alert">Waypoint preview: {error.message}</span>
  ) : null;
});
