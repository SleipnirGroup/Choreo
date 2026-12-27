import {
  dragEdits,
  useGeometryHandleInteraction,
  type Drag,
  type GeometryHandlesProps
} from "@choreo/expression-ui";
import type { Pose2d, RobotConfig } from "@choreo/document";
import { observer } from "mobx-react";
import { isAlive } from "mobx-state-tree";
import {
  useEffect,
  useRef,
  useState,
  type PointerEvent,
  type RefObject,
  type SVGProps
} from "react";
import { flushSync } from "react-dom";
import { toast } from "react-toastify";
import { doc, uiState } from "../../../document/DocumentManager";
import { useExpressions } from "../../../document/ExpressionContext";
import type { IHolonomicWaypointStore } from "../../../document/HolonomicWaypointStore";
import { rewriteWaypointPose } from "../../../document/waypointPose";
import { useEvaluatedRobotConfig } from "../../config/robotconfig/RobotConfigSummary";
import { placeholderBumpers, waypointDimensions } from "./WaypointAppearance";

type Geometry = GeometryHandlesProps["geometry"];
type Analysis = { source: string; revision: number; geometry: Geometry };
type PendingDrag = {
  pointerId: number;
  mode: "position" | "heading";
  start: { x: number; y: number };
  point: { x: number; y: number };
  shift: boolean;
  down: boolean;
  source: string;
  revision: number;
};

const targetRadius = 0.1;
const targetSideLength =
  2 * targetRadius * Math.sqrt((Math.PI * Math.sqrt(3)) / 3);

const WaypointShape = observer(function WaypointShape({
  waypoint,
  index,
  pose,
  bumpers,
  placeholder,
  centerHandle,
  headingHandle
}: {
  waypoint: IHolonomicWaypointStore;
  index: number;
  pose: Pose2d;
  bumpers: RobotConfig["bumpers"]["vertices"];
  placeholder: boolean;
  centerHandle: SVGProps<SVGCircleElement>;
  headingHandle: SVGProps<SVGPolygonElement>;
}) {
  const count = doc.pathlist.activePath.params.waypoints.length;
  const selected = waypoint.selected;
  const hovered = doc.hovered(waypoint);
  const outline = selected
    ? "var(--select-yellow)"
    : hovered
      ? "white"
      : "var(--accent-purple)";
  const centerColor = selected
    ? "var(--select-yellow)"
    : hovered
      ? "white"
      : count > 1 && index === 0
        ? "green"
        : count > 1 && index === count - 1
          ? "red"
          : "var(--accent-purple)";
  const { size, front } = waypointDimensions(bumpers);
  const side = targetSideLength * size;
  const height = (Math.sqrt(3) / 2) * side;
  return (
    <g
      id={`waypointGroup${index}`}
      data-waypoint-appearance
      data-waypoint-id={waypoint.uuid}
      transform={`translate(${pose.translation.x}, ${pose.translation.y}) rotate(${(pose.rotation.radians * 180) / Math.PI})`}
      onContextMenu={(event) => {
        event.preventDefault();
        event.stopPropagation();
        waypoint.setSelected(true);
        uiState.setContextMenuMouseSelection(event.nativeEvent);
        uiState.setContextMenuSelectedWaypoint(index);
        uiState.setContextMenuWaypointType(waypoint.type);
      }}
    >
      {waypoint.type === 0 && (
        <g pointerEvents="none">
          <polygon
            data-waypoint-bumpers
            points={bumpers.map(({ x, y }) => `${x},${y}`).join(" ")}
            stroke={outline}
            strokeWidth={6 * uiState.fieldScalingFactor}
            strokeLinecap="square"
            fill="transparent"
            vectorEffect="non-scaling-stroke"
            strokeDasharray={placeholder ? "6 6" : undefined}
          />
        </g>
      )}
      {waypoint.fixHeading && (
        <polygon
          id={`rotateTarget${index}`}
          data-waypoint-heading
          transform={`translate(${front},0)`}
          fill={outline}
          strokeWidth={0.03}
          stroke="black"
          points={`${-height / 2},${side / 2} ${-height / 2},${-side / 2} ${height / 2},0`}
          {...headingHandle}
        />
      )}
      <circle
        id={`dragTarget${index}`}
        data-waypoint-center
        cx={0}
        cy={0}
        r={targetRadius * 1.5 * size}
        fill={waypoint.fixTranslation ? centerColor : "transparent"}
        stroke={waypoint.fixTranslation ? "black" : centerColor}
        strokeWidth={0.03}
        {...centerHandle}
      />
    </g>
  );
});

function pendingEdits(pending: PendingDrag, geometry: Geometry) {
  if (
    pending.mode === "heading" &&
    !geometry.components.find((component) => component.id === "heading")
      ?.editable
  )
    return [];
  const value = (id: string) => {
    const component = geometry.components.find((item) => item.id === id);
    if (!component) throw new Error(`Missing Pose component: ${id}`);
    return component.value;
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

function previewPose(geometry: Geometry, pending: PendingDrag): Pose2d {
  const edits = pendingEdits(pending, geometry);
  const value = (id: string) => {
    const result =
      edits.find((edit) => edit.id === id)?.value ??
      geometry.components.find((component) => component.id === id)?.value;
    if (result === undefined) throw new Error(`Missing Pose component: ${id}`);
    return result;
  };
  return {
    translation: { x: value("x"), y: value("y") },
    rotation: { radians: value("heading") }
  };
}

function WaypointGeometry({
  waypoint,
  index,
  geometry,
  frame,
  bumpers,
  placeholder,
  onCommit
}: {
  waypoint: IHolonomicWaypointStore;
  index: number;
  geometry: Geometry;
  frame: RefObject<SVGGElement | null>;
  bumpers: RobotConfig["bumpers"]["vertices"];
  placeholder: boolean;
  onCommit: GeometryHandlesProps["onCommit"];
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
    onError: (failure) =>
      toast.error(failure instanceof Error ? failure.message : String(failure))
  });
  const [focused, setFocused] = useState<string>();
  const x = value("x");
  const y = value("y");
  const heading = value("heading");
  const center = { x, y };
  const { front } = waypointDimensions(bumpers);
  const headingPoint = {
    x: x + front * Math.cos(heading),
    y: y + front * Math.sin(heading)
  };
  function handle<Element extends SVGElement>(
    label: string,
    location: { x: number; y: number },
    mode: "position" | "heading",
    enabled: boolean
  ): SVGProps<Element> & { "data-geometry-handle": string } {
    return {
      role: "group",
      "aria-roledescription": "geometry handle",
      "aria-label": label,
      "aria-disabled": !enabled || committing.current,
      "aria-description": enabled
        ? mode === "heading"
          ? "Drag to rotate. Hold Shift to snap to 5 degrees, or use the arrow keys."
          : "Drag to move. Hold Shift to constrain movement to an axis, or use the arrow keys."
        : "This expression component is not editable with geometry handles.",
      "aria-keyshortcuts": "ArrowLeft ArrowRight ArrowUp ArrowDown",
      tabIndex: enabled && !committing.current ? 0 : -1,
      "data-geometry-handle": label,
      ...(focused === label ? { stroke: "white" } : {}),
      pointerEvents: "all",
      style: { cursor: enabled ? "grab" : "not-allowed", touchAction: "none" },
      onPointerDown: (event) => {
        if (enabled) begin(event, mode, "", center);
        else event.stopPropagation();
      },
      onClick: (event) => event.stopPropagation(),
      onFocus: () => setFocused(label),
      onBlur: () => setFocused(undefined),
      onKeyDown: (event) => {
        if (enabled) nudge(event, mode, "", location, center);
      }
    };
  }
  return (
    <g
      data-geometry-overlay="Pose"
      onPointerMove={move}
      onPointerUp={end}
      onPointerCancel={(event) => {
        if (active.current?.pointerId === event.pointerId) cancel();
      }}
    >
      <WaypointShape
        waypoint={waypoint}
        index={index}
        pose={{ translation: center, rotation: { radians: heading } }}
        bumpers={bumpers}
        placeholder={placeholder}
        centerHandle={handle<SVGCircleElement>(
          "Geometry position",
          center,
          "position",
          canEdit("x") || canEdit("y")
        )}
        headingHandle={handle<SVGPolygonElement>(
          "Geometry heading",
          headingPoint,
          "heading",
          canEdit("heading")
        )}
      />
    </g>
  );
}

export default observer(function OverlayWaypoint({
  waypoint,
  index
}: {
  waypoint: IHolonomicWaypointStore;
  index: number;
}) {
  const expression = useExpressions();
  const robot = useEvaluatedRobotConfig();
  const bumpers = robot.config?.bumpers.vertices ?? placeholderBumpers;
  const client = expression.client;
  const source = waypoint.pose.exp;
  const draft = waypoint.pose.draft ?? source;
  const revision = expression.variablesRevision;
  const selected = waypoint.selected;
  const frame = useRef<SVGGElement | null>(null);
  const active = useRef(true);
  const latest = useRef({ client, expression, draft });
  latest.current = { client, expression, draft };
  const [analysis, setAnalysis] = useState<Analysis>();
  const [pending, setPending] = useState<PendingDrag>();
  const [error, setError] = useState("");
  const [focused, setFocused] = useState(false);

  useEffect(() => {
    active.current = true;
    return () => {
      active.current = false;
    };
  }, []);

  useEffect(() => {
    if (!selected || !client || !expression.published) {
      setAnalysis(undefined);
      setError("");
      return;
    }
    const abort = new AbortController();
    const timer = window.setTimeout(
      () => {
        void client.analyzeGeometryHandles(source, abort.signal).then(
          (geometry) => {
            if (
              abort.signal.aborted ||
              !active.current ||
              !isAlive(waypoint) ||
              waypoint.pose.exp !== source ||
              !latest.current.expression.isCurrent(revision)
            )
              return;
            if (
              geometry.type !== "Pose" ||
              !["x", "y", "heading"].every((id) =>
                geometry.components.some((component) => component.id === id)
              )
            ) {
              setAnalysis(undefined);
              setError("Waypoint expression does not evaluate to a Pose.");
              return;
            }
            setAnalysis({ source, revision, geometry });
            setError("");
          },
          (failure: unknown) => {
            if (abort.signal.aborted) return;
            setAnalysis(undefined);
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
    pending !== undefined,
    revision,
    selected,
    source,
    waypoint
  ]);

  const isCurrent = (candidate: Analysis) =>
    active.current &&
    isAlive(waypoint) &&
    waypoint.selected &&
    waypoint.pose.exp === candidate.source &&
    latest.current.draft === candidate.source &&
    latest.current.client === client &&
    latest.current.expression.isCurrent(candidate.revision);
  const current =
    analysis && analysis.source === source && isCurrent(analysis)
      ? analysis
      : undefined;
  const commit: GeometryHandlesProps["onCommit"] = async (geometry, edits) => {
    if (
      !client ||
      !current ||
      geometry !== current.geometry ||
      !isCurrent(current)
    ) {
      throw new Error(
        "The waypoint expression changed before the geometry edit."
      );
    }
    const updated = await rewriteWaypointPose(client, geometry, edits, () =>
      isCurrent(current)
    );
    flushSync(() => {
      waypoint.pose.deserialize(updated.pose);
      waypoint.pose.setDraft(updated.pose.exp);
      setAnalysis({
        ...current,
        source: updated.pose.exp,
        geometry: updated.geometry
      });
    });
  };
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
    if (
      !selected ||
      source !== pending.source ||
      revision !== pending.revision ||
      draft !== pending.source ||
      !expression.isCurrent(pending.revision)
    ) {
      setPending(undefined);
      toast.error("The waypoint expression changed during the geometry edit.");
      return;
    }
    if (error) {
      setPending(undefined);
      toast.error(error);
      return;
    }
    if (pending.down) return;
    if (
      pending.start.x === pending.point.x &&
      pending.start.y === pending.point.y
    ) {
      setPending(undefined);
      return;
    }
    if (!current) return;
    const edits = pendingEdits(pending, current.geometry);
    setPending(undefined);
    if (edits.length) {
      void commitRef
        .current(current.geometry, edits)
        .catch((failure: unknown) =>
          toast.error(
            failure instanceof Error ? failure.message : String(failure)
          )
        );
    }
  }, [current, draft, error, expression, pending, revision, selected, source]);

  function coordinates(event: PointerEvent<SVGElement>) {
    const matrix = frame.current?.getScreenCTM();
    const svg = event.currentTarget.ownerSVGElement;
    if (!matrix || !svg) return null;
    const point = svg.createSVGPoint();
    point.x = event.clientX;
    point.y = event.clientY;
    return point.matrixTransform(matrix.inverse());
  }
  function startPending(
    event: PointerEvent<SVGElement>,
    mode: PendingDrag["mode"]
  ) {
    if (event.button !== 0 || !client || !expression.published) return;
    if (selected && draft !== source) {
      event.stopPropagation();
      toast.error("Finish editing the waypoint expression before dragging.");
      return;
    }
    const start = coordinates(event);
    if (!start) return;
    event.preventDefault();
    event.stopPropagation();
    const target = event.currentTarget;
    // Selection reorders waypoints in the SVG, which releases pointer capture.
    flushSync(() => waypoint.setSelected(true));
    target.setPointerCapture(event.pointerId);
    setError("");
    setPending({
      pointerId: event.pointerId,
      mode,
      start: { x: start.x, y: start.y },
      point: { x: start.x, y: start.y },
      shift: event.shiftKey,
      down: true,
      source,
      revision
    });
  }

  const pose = waypoint.pose.val;
  return (
    <g ref={frame}>
      {current && !pending ? (
        <WaypointGeometry
          waypoint={waypoint}
          index={index}
          geometry={current.geometry}
          frame={frame}
          bumpers={bumpers}
          placeholder={!robot.config}
          onCommit={commit}
        />
      ) : (
        <g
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
            waypoint.setSelected(true);
          }}
          onKeyDown={(event) => {
            if (!selected && (event.key === "Enter" || event.key === " ")) {
              event.preventDefault();
              event.stopPropagation();
              waypoint.setSelected(true);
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
            if (pending?.pointerId === event.pointerId) setPending(undefined);
          }}
        >
          {pose && (
            <WaypointShape
              waypoint={waypoint}
              index={index}
              pose={
                current && pending
                  ? previewPose(current.geometry, pending)
                  : pose
              }
              bumpers={bumpers}
              placeholder={!robot.config}
              centerHandle={{
                ...(focused ? { stroke: "white" } : {}),
                pointerEvents: "all",
                style: { cursor: "grab", touchAction: "none" },
                onPointerDown: (event) => startPending(event, "position")
              }}
              headingHandle={{
                pointerEvents: "all",
                style: { cursor: "grab", touchAction: "none" },
                onPointerDown: (event) => startPending(event, "heading")
              }}
            />
          )}
        </g>
      )}
      {error && (
        <text role="alert" x={-8} y={-4} fill="red" fontSize={0.2}>
          Waypoint preview unavailable: {error}
        </text>
      )}
    </g>
  );
});
