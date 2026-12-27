import { useEffect, useRef, useState, type RefObject } from "react";
import { flushSync } from "react-dom";
import { observer } from "mobx-react";
import { toast } from "react-toastify";
import {
  dragEdits,
  useGeometryHandleInteraction,
  type Drag,
  type GeometryHandlesProps
} from "@choreo/expression-ui";
import type { RobotConfig, Waypoint } from "@choreo/document";
import type { IProjectDocumentStore } from "../../../document/ProjectDocumentStore";
import { useExpressions } from "../../../document/ExpressionContext";
import WaypointAppearance, { waypointDimensions } from "./WaypointAppearance";

type Analysis = {
  source: string;
  trajectoryId: string;
  waypointId: string;
  variablesRevision: number;
  sessionRevision: number;
  handles: Parameters<GeometryHandlesProps["onCommit"]>[0];
};

type PendingDrag = {
  pointerId: number;
  mode: "position" | "heading";
  start: { x: number; y: number };
  point: { x: number; y: number };
  shift: boolean;
  down: boolean;
  source: string;
  sessionRevision: number;
  variablesRevision: number;
};

export default observer(function WaypointHandles({
  document,
  trajectoryId,
  waypointId,
  frame,
  draft,
  index,
  count,
  bumpers,
  selected = true,
  hovered = false,
  onSelect
}: {
  document: IProjectDocumentStore;
  trajectoryId: string;
  waypointId: string;
  frame: RefObject<SVGGElement | null>;
  draft: string;
  index: number;
  count: number;
  bumpers?: RobotConfig["bumpers"]["vertices"];
  selected?: boolean;
  hovered?: boolean;
  onSelect?: () => void;
}) {
  const expression = useExpressions();
  const source = document.trajectories
    .get(trajectoryId)
    ?.document.params.waypoints.find((point) => point.uuid === waypointId)
    ?.pose.exp;
  const variablesRevision = document.variablesRevision;
  const sessionRevision = document.sessionRevision;
  const [analysis, setAnalysis] = useState<Analysis | null>(null);
  const [error, setError] = useState("");
  const [pending, setPending] = useState<PendingDrag | null>(null);
  const [focused, setFocused] = useState(false);
  const active = useRef(true);
  const published = useRef(expression.published);
  published.current = expression.published;
  const client = expression.client;
  const identity = useRef({
    trajectoryId,
    waypointId,
    client,
    draft,
    selected
  });
  identity.current = { trajectoryId, waypointId, client, draft, selected };

  useEffect(() => {
    active.current = true;
    return () => {
      active.current = false;
    };
  }, []);

  useEffect(() => {
    if (!selected || !client || !expression.published || source === undefined) {
      setAnalysis(null);
      setError("");
      return;
    }
    const abort = new AbortController();
    const timer = window.setTimeout(
      () => {
        void client.analyzeGeometryHandles(source, abort.signal).then(
          (handles) => {
            if (abort.signal.aborted) return;
            if (
              handles.type !== "Pose" ||
              !["x", "y", "heading"].every((id) =>
                handles.components.some((component) => component.id === id)
              )
            ) {
              setAnalysis(null);
              setError("Waypoint expression does not evaluate to a Pose.");
              return;
            }
            setAnalysis({
              source,
              trajectoryId,
              waypointId,
              variablesRevision,
              sessionRevision,
              handles
            });
            setError("");
          },
          (failure: unknown) => {
            if (abort.signal.aborted) return;
            setAnalysis(null);
            setError(
              failure instanceof Error ? failure.message : String(failure)
            );
          }
        );
      },
      pending ? 0 : 150
    );
    return () => {
      window.clearTimeout(timer);
      abort.abort();
    };
  }, [
    client,
    expression.published,
    source,
    trajectoryId,
    waypointId,
    variablesRevision,
    sessionRevision,
    selected,
    Boolean(pending)
  ]);

  const isCurrent = (candidate: Analysis) =>
    active.current &&
    published.current &&
    identity.current.selected &&
    identity.current.client === client &&
    identity.current.draft === candidate.source &&
    identity.current.trajectoryId === candidate.trajectoryId &&
    identity.current.waypointId === candidate.waypointId &&
    candidate.sessionRevision === document.sessionRevision &&
    candidate.variablesRevision === document.variablesRevision &&
    document.trajectories
      .get(trajectoryId)
      ?.document.params.waypoints.find((point) => point.uuid === waypointId)
      ?.pose.exp === candidate.source;

  const current =
    analysis && analysis.source === source && isCurrent(analysis)
      ? analysis
      : null;
  const commit: GeometryHandlesProps["onCommit"] = async (handles, edits) => {
    if (
      !client ||
      !current ||
      current.handles !== handles ||
      !isCurrent(current)
    ) {
      throw new Error(
        "The waypoint expression changed before the geometry edit."
      );
    }
    const abort = new AbortController();
    const rewritten = await client.editGeometryHandle(
      handles.handleId,
      edits,
      abort.signal
    );
    if (!isCurrent(current)) {
      throw new Error(
        "The waypoint expression changed during the geometry edit."
      );
    }
    const refreshed = await client.analyzeGeometryHandles(
      rewritten,
      abort.signal
    );
    if (!isCurrent(current) || refreshed.type !== "Pose") {
      throw new Error(
        "The waypoint expression changed during the geometry edit."
      );
    }
    const value = (id: "x" | "y" | "heading") => {
      const component = refreshed.components.find((item) => item.id === id);
      if (!component) throw new Error(`Missing Pose component: ${id}`);
      return component.value;
    };
    const pose = {
      translation: { x: value("x"), y: value("y") },
      rotation: { radians: value("heading") }
    };
    flushSync(() => {
      document.editTrajectory(trajectoryId, (draft) => {
        const waypoint = draft.params.waypoints.find(
          (point) => point.uuid === waypointId
        );
        if (!waypoint || waypoint.pose.exp !== current.source) {
          throw new Error(
            "The waypoint expression changed during the geometry edit."
          );
        }
        waypoint.pose = { exp: rewritten, val: pose };
      });
      setAnalysis({
        ...current,
        source: rewritten,
        handles: refreshed
      });
    });
  };
  const waypoint = document.trajectories
    .get(trajectoryId)
    ?.document.params.waypoints.find((point) => point.uuid === waypointId);
  const commitRef = useRef(commit);
  commitRef.current = commit;
  useEffect(() => {
    if (!pending?.down) return;
    const updateShift = (event: KeyboardEvent) => {
      if (event.key !== "Shift") return;
      setPending((drag) =>
        drag?.down ? { ...drag, shift: event.type === "keydown" } : drag
      );
    };
    window.addEventListener("keydown", updateShift);
    window.addEventListener("keyup", updateShift);
    return () => {
      window.removeEventListener("keydown", updateShift);
      window.removeEventListener("keyup", updateShift);
    };
  }, [pending?.down]);
  useEffect(() => {
    if (!pending) return;
    if (!selected) {
      setPending(null);
      return;
    }
    if (
      !expression.published ||
      source !== pending.source ||
      sessionRevision !== pending.sessionRevision ||
      variablesRevision !== pending.variablesRevision ||
      draft !== pending.source
    ) {
      setPending(null);
      toast.error("The waypoint expression changed during the geometry edit.");
      return;
    }
    if (error) {
      setPending(null);
      toast.error(error);
      return;
    }
    if (pending.down) return;
    if (
      pending.start.x === pending.point.x &&
      pending.start.y === pending.point.y
    ) {
      setPending(null);
      return;
    }
    if (!current) return;
    const edits = pendingEdits(pending, current.handles);
    setPending(null);
    if (edits.length) {
      void commitRef
        .current(current.handles, edits)
        .catch((failure: unknown) =>
          toast.error(
            failure instanceof Error ? failure.message : String(failure)
          )
        );
    }
  }, [
    pending,
    selected,
    source,
    sessionRevision,
    variablesRevision,
    error,
    current,
    draft,
    expression.published
  ]);

  if (current && waypoint && !pending) {
    return (
      <WaypointGeometry
        geometry={current.handles}
        frame={frame}
        waypoint={waypoint}
        index={index}
        count={count}
        bumpers={bumpers}
        onCommit={commit}
        onError={(failure) =>
          toast.error(
            failure instanceof Error ? failure.message : String(failure)
          )
        }
      />
    );
  }
  function coordinates(event: React.PointerEvent<SVGElement>) {
    const matrix = frame.current?.getScreenCTM();
    const svg = event.currentTarget.ownerSVGElement;
    if (!matrix || !svg) return null;
    const point = svg.createSVGPoint();
    point.x = event.clientX;
    point.y = event.clientY;
    return point.matrixTransform(matrix.inverse());
  }
  function startPending(
    event: React.PointerEvent<SVGCircleElement>,
    mode: PendingDrag["mode"]
  ) {
    if (event.button !== 0 || !source || !client || !expression.published)
      return;
    if (selected && draft !== source) {
      event.stopPropagation();
      toast.error("Finish editing the waypoint expression before dragging.");
      return;
    }
    const start = coordinates(event);
    if (!start) return;
    event.preventDefault();
    event.stopPropagation();
    event.currentTarget.setPointerCapture(event.pointerId);
    setError("");
    setPending({
      pointerId: event.pointerId,
      mode,
      start: { x: start.x, y: start.y },
      point: { x: start.x, y: start.y },
      shift: event.shiftKey,
      down: true,
      source,
      sessionRevision,
      variablesRevision
    });
    onSelect?.();
  }
  const preview =
    waypoint?.pose.val && current && pending
      ? previewPose(current.handles, pending)
      : waypoint?.pose.val;
  const { front, size } = waypointDimensions(bumpers);
  const heading = preview?.rotation.radians ?? 0;
  const center = preview?.translation;
  return (
    <g
      data-geometry-overlay="waypoint"
      data-waypoint-id={waypointId}
      role={selected ? undefined : "button"}
      tabIndex={selected ? undefined : 0}
      aria-label={
        selected ? undefined : `Select waypoint ${index + 1} on field`
      }
      style={{ outline: "none" }}
      onFocus={() => setFocused(true)}
      onBlur={() => setFocused(false)}
      onClick={(event) => {
        event.stopPropagation();
        if (!selected) onSelect?.();
      }}
      onKeyDown={(event) => {
        if (!selected && (event.key === "Enter" || event.key === " ")) {
          event.preventDefault();
          event.stopPropagation();
          onSelect?.();
        }
      }}
      onPointerMove={(event) => {
        if (!pending?.down || pending.pointerId !== event.pointerId) return;
        const point = coordinates(event);
        if (point)
          setPending({
            ...pending,
            point: { x: point.x, y: point.y },
            shift: event.shiftKey
          });
      }}
      onPointerUp={(event) => {
        if (!pending?.down || pending.pointerId !== event.pointerId) return;
        const point = coordinates(event);
        setPending({
          ...pending,
          point: point ? { x: point.x, y: point.y } : pending.point,
          shift: event.shiftKey,
          down: false
        });
      }}
      onPointerCancel={(event) => {
        if (pending?.pointerId === event.pointerId) setPending(null);
      }}
    >
      {waypoint?.pose.val && (
        <WaypointAppearance
          waypoint={waypoint}
          pose={preview ?? waypoint.pose.val}
          index={index}
          count={count}
          selected={selected}
          hovered={hovered}
          bumpers={bumpers}
        />
      )}
      {center && (
        <>
          <circle
            cx={center.x}
            cy={center.y}
            r={Math.max(0.1, 0.15 * size)}
            fill="transparent"
            stroke={focused ? "white" : "transparent"}
            strokeWidth={0.025}
            pointerEvents="fill"
            style={{ cursor: "grab", touchAction: "none", outline: "none" }}
            onPointerDown={(event) => startPending(event, "position")}
          />
          {waypoint?.fixHeading && (
            <circle
              cx={center.x + front * Math.cos(heading)}
              cy={center.y + front * Math.sin(heading)}
              r={Math.max(0.1, 0.15 * size)}
              fill="transparent"
              pointerEvents="fill"
              style={{ cursor: "grab", touchAction: "none", outline: "none" }}
              onPointerDown={(event) => startPending(event, "heading")}
            />
          )}
        </>
      )}
      {error && (
        <text
          role="alert"
          x={-8}
          y={-4}
          fill="red"
          style={{ fontSize: "0.2px" }}
        >
          Waypoint preview unavailable: {error}
        </text>
      )}
    </g>
  );
});

function pendingEdits(pending: PendingDrag, geometry: Analysis["handles"]) {
  if (
    pending.mode === "heading" &&
    !geometry.components.find((component) => component.id === "heading")
      ?.editable
  ) {
    return [];
  }
  const value = (id: string) => {
    const item = geometry.components.find((component) => component.id === id);
    if (!item) throw new Error(`Missing Pose component: ${id}`);
    return item.value;
  };
  const drag: Drag = {
    pointerId: pending.pointerId,
    geometry,
    mode: pending.mode,
    prefix: "",
    start: pending.start,
    center: { x: value("x"), y: value("y") },
    heading: value("heading"),
    edits: []
  };
  return dragEdits(drag, pending.point, pending.shift);
}

function previewPose(geometry: Analysis["handles"], pending: PendingDrag) {
  const edits = pendingEdits(pending, geometry);
  const value = (id: string) =>
    edits.find((edit) => edit.id === id)?.value ??
    geometry.components.find((component) => component.id === id)!.value;
  return {
    translation: { x: value("x"), y: value("y") },
    rotation: { radians: value("heading") }
  };
}

function WaypointGeometry({
  geometry,
  frame,
  waypoint,
  index,
  count,
  bumpers,
  onCommit,
  onError
}: Pick<GeometryHandlesProps, "geometry" | "frame" | "onCommit" | "onError"> & {
  waypoint: Waypoint;
  index: number;
  count: number;
  bumpers?: RobotConfig["bumpers"]["vertices"];
}) {
  const {
    active,
    committing,
    value,
    canEdit,
    begin,
    move,
    end,
    cancel,
    nudge
  } = useGeometryHandleInteraction({
    geometry,
    frame,
    editable: true,
    onCommit,
    onError
  });
  const [focused, setFocused] = useState<string>();
  const x = value("x");
  const y = value("y");
  const heading = value("heading");
  const { front, size } = waypointDimensions(bumpers);
  const center = { x, y };
  const headingPoint = {
    x: x + front * Math.cos(heading),
    y: y + front * Math.sin(heading)
  };
  const positionEnabled = canEdit("x") || canEdit("y");
  const headingEnabled = canEdit("heading");
  function handle(
    label: string,
    location: { x: number; y: number },
    mode: "position" | "heading",
    enabled: boolean
  ) {
    return (
      <circle
        role="group"
        aria-roledescription="geometry handle"
        aria-label={label}
        aria-disabled={!enabled || committing.current}
        aria-description={
          enabled
            ? mode === "heading"
              ? "Drag to rotate. Hold Shift to snap to 5 degrees, or use the arrow keys."
              : "Drag to move. Hold Shift to constrain movement to an axis, or use the arrow keys."
            : "This expression component is not editable with geometry handles."
        }
        aria-keyshortcuts="ArrowLeft ArrowRight ArrowUp ArrowDown"
        tabIndex={enabled && !committing.current ? 0 : -1}
        data-geometry-handle={label}
        cx={location.x}
        cy={location.y}
        r={Math.max(0.1, 0.15 * size)}
        fill="transparent"
        stroke={focused === label ? "white" : "transparent"}
        strokeWidth={0.025}
        pointerEvents="fill"
        style={{
          cursor: enabled ? "grab" : "not-allowed",
          touchAction: "none",
          outline: "none"
        }}
        onPointerDown={(event) => {
          if (enabled) begin(event, mode, "", center);
          else event.stopPropagation();
        }}
        onClick={(event) => event.stopPropagation()}
        onFocus={() => setFocused(label)}
        onBlur={() => setFocused(undefined)}
        onKeyDown={(event) => {
          if (enabled) nudge(event, mode, "", location, center);
        }}
      />
    );
  }
  return (
    <g
      data-geometry-overlay="Pose"
      data-waypoint-id={waypoint.uuid}
      onPointerMove={move}
      onPointerUp={end}
      onPointerCancel={(event) => {
        if (active.current?.pointerId === event.pointerId) cancel();
      }}
    >
      <WaypointAppearance
        waypoint={waypoint}
        pose={{ translation: center, rotation: { radians: heading } }}
        index={index}
        count={count}
        selected
        bumpers={bumpers}
      />
      {handle("Geometry position", center, "position", positionEnabled)}
      {waypoint.fixHeading &&
        handle("Geometry heading", headingPoint, "heading", headingEnabled)}
    </g>
  );
}
