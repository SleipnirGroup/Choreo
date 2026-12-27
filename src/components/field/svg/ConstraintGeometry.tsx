import { useEffect, useRef, useState, type RefObject } from "react";
import { observer } from "mobx-react";
import { toast } from "react-toastify";
import {
  GeometryHandles,
  type GeometryHandlesProps
} from "@choreo/expression-ui";
import type { Constraint, TrajectoryFile, WaypointID } from "@choreo/document";
import type { IProjectDocumentStore } from "../../../document/ProjectDocumentStore";
import { useExpressions } from "../../../document/ExpressionContext";

function scopeIndex(
  id: WaypointID,
  points: TrajectoryFile["params"]["waypoints"]
) {
  if (id === "first") return 0;
  if (id === "last") return points.length - 1;
  return points.findIndex((point) => point.uuid === id.uuid);
}

function GeometryExpression({
  document,
  trajectoryId,
  constraint,
  field,
  frame,
  draft,
  origin
}: {
  document: IProjectDocumentStore;
  trajectoryId: string;
  constraint: Constraint;
  field: "target" | "heading";
  frame: RefObject<SVGGElement | null>;
  draft?: string;
  origin?: { x: number; y: number; rotation: number };
}) {
  const expression = useExpressions();
  const client = expression.client;
  const data = constraint.data;
  const source =
    field === "target"
      ? data.type === "PointAt"
        ? data.target.exp
        : undefined
      : data.type === "PointAt" || data.type === "Heading"
        ? data.heading.exp
        : undefined;
  const sessionRevision = document.sessionRevision;
  const variablesRevision = document.variablesRevision;
  const localFrame = useRef<SVGGElement | null>(null);
  const active = useRef(true);
  const originKey = origin
    ? `${origin.x},${origin.y},${origin.rotation}`
    : undefined;
  const currentContext = useRef({
    client,
    published: expression.published,
    draft,
    trajectoryId,
    constraintId: constraint.uuid,
    originKey
  });
  currentContext.current = {
    client,
    published: expression.published,
    draft,
    trajectoryId,
    constraintId: constraint.uuid,
    originKey
  };
  const [analysis, setAnalysis] = useState<{
    source: string;
    session: number;
    variables: number;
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
    if (!client || !expression.published || source === undefined) {
      setAnalysis(undefined);
      return;
    }
    const abort = new AbortController();
    void client.analyzeGeometryHandles(source, abort.signal).then(
      (geometry) => {
        if (abort.signal.aborted) return;
        if (
          geometry.type !== (field === "target" ? "Translation" : "Rotation")
        ) {
          setAnalysis(undefined);
          setError(
            `Expected a ${field === "target" ? "Translation" : "Rotation"} expression.`
          );
          return;
        }
        setAnalysis({
          source,
          session: sessionRevision,
          variables: variablesRevision,
          geometry
        });
        setError("");
      },
      (failure: unknown) => {
        if (abort.signal.aborted) return;
        setAnalysis(undefined);
        setError(failure instanceof Error ? failure.message : String(failure));
      }
    );
    return () => abort.abort();
  }, [
    client,
    expression.published,
    field,
    source,
    sessionRevision,
    variablesRevision
  ]);

  const currentSource = () => {
    const current = document.trajectories
      .get(trajectoryId)
      ?.document.params.constraints.find(
        (item) => item.uuid === constraint.uuid
      )?.data;
    return field === "target"
      ? current?.type === "PointAt"
        ? current.target.exp
        : undefined
      : current?.type === "PointAt" || current?.type === "Heading"
        ? current.heading.exp
        : undefined;
  };
  const isCurrent = () =>
    Boolean(
      analysis &&
      active.current &&
      currentContext.current.client === client &&
      currentContext.current.trajectoryId === trajectoryId &&
      currentContext.current.constraintId === constraint.uuid &&
      currentContext.current.originKey === originKey &&
      currentContext.current.published &&
      (currentContext.current.draft === undefined ||
        currentContext.current.draft === analysis.source) &&
      document.sessionRevision === analysis.session &&
      document.variablesRevision === analysis.variables &&
      currentSource() === analysis.source
    );

  const commit: GeometryHandlesProps["onCommit"] = async (geometry, edits) => {
    if (
      !client ||
      !analysis ||
      geometry !== analysis.geometry ||
      !isCurrent()
    ) {
      throw new Error("The constraint expression changed before editing.");
    }
    const controller = new AbortController();
    const rewritten = await client.editGeometryHandle(
      geometry.handleId,
      edits,
      controller.signal
    );
    if (!isCurrent())
      throw new Error("The constraint expression changed during editing.");
    const refreshed = await client.analyzeGeometryHandles(
      rewritten,
      controller.signal
    );
    if (!isCurrent() || refreshed.type !== geometry.type) {
      throw new Error("The constraint expression changed during editing.");
    }
    const value = (id: string) => {
      const component = refreshed.components.find((item) => item.id === id);
      if (!component || !Number.isFinite(component.value))
        throw new Error(`Missing geometry component ${id}.`);
      return component.value;
    };
    document.editTrajectory(trajectoryId, (path) => {
      const current = path.params.constraints.find(
        (item) => item.uuid === constraint.uuid
      );
      if (!current) throw new Error("Constraint no longer exists.");
      if (
        field === "target" &&
        current.data.type === "PointAt" &&
        current.data.target.exp === analysis.source
      ) {
        current.data.target = {
          exp: rewritten,
          val: { x: value("x"), y: value("y") }
        };
      } else if (
        field === "heading" &&
        (current.data.type === "PointAt" || current.data.type === "Heading") &&
        current.data.heading.exp === analysis.source
      ) {
        current.data.heading = {
          exp: rewritten,
          val: { radians: value("heading") }
        };
      } else {
        throw new Error("The constraint expression changed during editing.");
      }
    });
  };

  const geometry =
    analysis && analysis.source === source && isCurrent()
      ? analysis.geometry
      : undefined;
  const content = geometry && (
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
  );
  return (
    <g
      ref={localFrame}
      transform={
        origin
          ? `translate(${origin.x} ${origin.y}) rotate(${(origin.rotation * 180) / Math.PI})`
          : undefined
      }
    >
      {content}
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
}

export default observer(function ConstraintGeometry({
  document,
  trajectoryId,
  constraint,
  frame,
  selected,
  draft
}: {
  document: IProjectDocumentStore;
  trajectoryId: string;
  constraint: Constraint;
  frame: RefObject<SVGGElement | null>;
  selected: boolean;
  draft?: { target?: string; heading?: string };
}) {
  const trajectory = document.trajectories.get(trajectoryId)?.document;
  if (!trajectory) return null;
  const points = trajectory.params.waypoints;
  const from = scopeIndex(constraint.from, points);
  const to =
    constraint.to === undefined ? from : scopeIndex(constraint.to, points);
  if (from < 0 || to < 0) return null;
  const start = Math.min(from, to);
  const end = Math.max(from, to);
  const anchor = points[start]?.pose.val;
  const color = selected ? "var(--select-yellow)" : "white";
  return (
    <g aria-label="Constraint range overlay">
      {points.slice(start, end + 1).map((point, index) => {
        const position = point.pose.val?.translation;
        const next = points[start + index + 1]?.pose.val?.translation;
        return (
          position && (
            <g key={point.uuid} pointerEvents="none">
              <circle
                cx={position.x}
                cy={position.y}
                r={0.22}
                fill="none"
                stroke={color}
                strokeWidth={0.05}
              />
              {start + index < end && next && (
                <line
                  x1={position.x}
                  y1={position.y}
                  x2={next.x}
                  y2={next.y}
                  stroke={color}
                  strokeWidth={0.07}
                  strokeDasharray="0.15 0.1"
                />
              )}
            </g>
          )
        );
      })}
      {selected && constraint.data.type === "PointAt" && (
        <GeometryExpression
          document={document}
          trajectoryId={trajectoryId}
          constraint={constraint}
          field="target"
          frame={frame}
          draft={draft?.target}
        />
      )}
      {selected &&
        anchor &&
        (constraint.data.type === "PointAt" ||
          constraint.data.type === "Heading") && (
          <GeometryExpression
            document={document}
            trajectoryId={trajectoryId}
            constraint={constraint}
            field="heading"
            frame={frame}
            draft={draft?.heading}
            origin={{
              ...anchor.translation,
              rotation:
                constraint.data.type === "PointAt" ? anchor.rotation.radians : 0
            }}
          />
        )}
    </g>
  );
});
