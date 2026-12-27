import { GeometryHandles, type GeometryHandlesProps } from "@choreo/expression-ui";
import { observer } from "mobx-react";
import { isAlive, type Instance } from "mobx-state-tree";
import { useEffect, useRef, useState, type RefObject } from "react";
import { toast } from "react-toastify";
import type { IConstraintDataStore } from "../../../../document/ConstraintDataStore";
import type { ConstraintKey } from "../../../../document/UIData";
import { useExpressions } from "../../../../document/ExpressionContext";
import type { IHolonomicWaypointStore } from "../../../../document/HolonomicWaypointStore";
import type { RotationExpressionStore } from "../../../../document/RotationExpressionStore";
import type { TranslationExpressionStore } from "../../../../document/TranslationExpressionStore";

type GeometryExpression =
  | {
      kind: "translation";
      store: Instance<typeof TranslationExpressionStore>;
    }
  | {
      kind: "rotation";
      store: Instance<typeof RotationExpressionStore>;
    };

const GeometryHandle = observer(function GeometryHandle({
  expression: field,
  frame,
  origin
}: {
  expression: GeometryExpression;
  frame: RefObject<SVGGElement | null>;
  origin?: { x: number; y: number; rotation: number };
}) {
  const expression = useExpressions();
  const client = expression.client;
  const source = field.store.exp;
  const draft = field.store.draft;
  const revision = expression.variablesRevision;
  const originKey = origin
    ? `${origin.x},${origin.y},${origin.rotation}`
    : undefined;
  const localFrame = useRef<SVGGElement | null>(null);
  const active = useRef(true);
  const current = useRef({ client, expression, source, draft, originKey });
  current.current = { client, expression, source, draft, originKey };
  const [analysis, setAnalysis] = useState<{
    source: string;
    revision: number;
    geometry: GeometryHandlesProps["geometry"];
  }>();
  const [error, setError] = useState("");

  useEffect(() => {
    active.current = true;
    return () => {
      active.current = false;
    };
  }, []);

  useEffect(() => {
    if (!client || !expression.published) {
      setAnalysis(undefined);
      return;
    }
    const abort = new AbortController();
    const isCurrent = () =>
      !abort.signal.aborted &&
      active.current &&
      isAlive(field.store) &&
      field.store.exp === source &&
      current.current.client === client &&
      current.current.expression.isCurrent(revision);
    void client.analyzeGeometryHandles(source, abort.signal).then(
      (geometry) => {
        if (!isCurrent()) return;
        if (
          geometry.type !==
          (field.kind === "translation" ? "Translation" : "Rotation")
        ) {
          setAnalysis(undefined);
          setError(`Expected a ${field.kind} expression.`);
          return;
        }
        setAnalysis({ source, revision, geometry });
        setError("");
      },
      (failure: unknown) => {
        if (!isCurrent()) return;
        setAnalysis(undefined);
        setError(failure instanceof Error ? failure.message : String(failure));
      }
    );
    return () => abort.abort();
  }, [client, expression.published, field.kind, field.store, revision, source]);

  const isCurrent = () =>
    Boolean(
      analysis &&
      active.current &&
      isAlive(field.store) &&
      current.current.client === client &&
      current.current.expression.isCurrent(analysis.revision) &&
      current.current.originKey === originKey &&
      (current.current.draft === undefined ||
        current.current.draft === analysis.source) &&
      field.store.exp === analysis.source
    );

  const commit: GeometryHandlesProps["onCommit"] = async (geometry, edits) => {
    if (!client || !analysis || geometry !== analysis.geometry || !isCurrent()) {
      throw new Error("The constraint expression changed before editing.");
    }
    const controller = new AbortController();
    const rewritten = await client.editGeometryHandle(
      geometry.handleId,
      edits,
      controller.signal
    );
    if (!isCurrent()) {
      throw new Error("The constraint expression changed during editing.");
    }
    const refreshed = await client.analyzeGeometryHandles(
      rewritten,
      controller.signal
    );
    if (!isCurrent() || refreshed.type !== geometry.type) {
      throw new Error("The constraint expression changed during editing.");
    }
    const value = (id: string) => {
      const component = refreshed.components.find((item) => item.id === id);
      if (!component || !Number.isFinite(component.value)) {
        throw new Error(`Missing geometry component ${id}.`);
      }
      return component.value;
    };
    if (field.kind === "translation") {
      field.store.deserialize({
        exp: rewritten,
        val: { x: value("x"), y: value("y") }
      });
    } else {
      field.store.deserialize({
        exp: rewritten,
        val: { radians: value("heading") }
      });
    }
  };

  const geometry =
    analysis && analysis.source === source && isCurrent()
      ? analysis.geometry
      : undefined;
  return (
    <g
      ref={localFrame}
      transform={
        origin
          ? `translate(${origin.x} ${origin.y}) rotate(${(origin.rotation * 180) / Math.PI})`
          : undefined
      }
    >
      {geometry && (
        <GeometryHandles
          geometry={geometry}
          frame={origin ? localFrame : frame}
          editable
          onCommit={commit}
          onError={(failure) =>
            toast.error(
              failure instanceof Error ? failure.message : String(failure)
            )
          }
        />
      )}
      {error && (
        <text
          role="alert"
          x={0}
          y={0}
          transform="scale(1 -1)"
          fill="white"
          fontSize={0.2}
          pointerEvents="none"
        >
          {`Constraint geometry: ${error}`}
        </text>
      )}
    </g>
  );
});

export default observer(function PointAtOverlay({
  data,
  start
}: {
  data: IConstraintDataStore<ConstraintKey>;
  start?: IHolonomicWaypointStore;
}) {
  const frame = useRef<SVGGElement | null>(null);
  const pose = start?.pose.val;
  if (!pose) return null;
  const heading = data.getProperty("heading");
  if (heading.kind !== "rotation") {
    throw new Error("Constraint heading must be a rotation expression");
  }
  const target = data.type === "PointAt" ? data.getProperty("target") : undefined;
  if (target && target.kind !== "translation") {
    throw new Error("Point At target must be a translation expression");
  }
  return (
    <g ref={frame}>
      {target && target.kind === "translation" && (
        <GeometryHandle
          expression={{ kind: "translation", store: target }}
          frame={frame}
        />
      )}
      <GeometryHandle
        expression={{ kind: "rotation", store: heading }}
        frame={frame}
        origin={{
          x: pose.translation.x,
          y: pose.translation.y,
          rotation: data.type === "PointAt" ? pose.rotation.radians : 0
        }}
      />
    </g>
  );
});
