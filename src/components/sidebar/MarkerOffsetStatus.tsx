import { observer } from "mobx-react";
import { isAlive } from "mobx-state-tree";
import { useEffect, useRef, useState } from "react";
import type { IEventMarkerStore } from "../../document/EventMarkerStore";
import { useExpressions } from "../../document/ExpressionContext";
import {
  analyzeMarkerOffset,
  markerOffsetError
} from "../../document/markerOffset";

export default observer(function MarkerOffsetStatus({
  marker
}: {
  marker: IEventMarkerStore;
}) {
  const expression = useExpressions();
  const source = marker.from.offset.exp;
  const variables = expression.diagnostics.source;
  const revision = expression.variablesRevision;
  const current = useRef({ source, revision, expression });
  current.current = { source, revision, expression };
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
      isAlive(marker) &&
      current.current.expression.client === client &&
      current.current.expression.isCurrent(revision) &&
      current.current.revision === revision &&
      current.current.source === source &&
      marker.from.offset.exp === source;
    void analyzeMarkerOffset(client, source, abort.signal).then(
      (result) => {
        if (!isCurrent()) return;
        if ("error" in result) {
          setError({
            source,
            revision,
            message: markerOffsetError(result.error, marker.from.offset.val)
          });
          return;
        }
        try {
          marker.from.cacheOffset(source, result.value);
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
  }, [
    expression.client,
    expression.published,
    marker,
    revision,
    source,
    variables
  ]);

  return error?.source === source && error.revision === revision ? (
    <span
      role="alert"
      style={{ gridColumn: "1 / -1", overflowWrap: "anywhere" }}
    >
      {error.message}
    </span>
  ) : null;
});
