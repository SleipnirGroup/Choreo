import { useLayoutEffect, useRef, useState, type RefObject } from "react";
import type { GeometryHandles as GeometryHandleAnalysis } from "@choreo/expression-types";
import type { Drag } from "./geometryDrag";
import type { Freedom } from "./GeometryHandleShapes";
import { GeometrySnapGuide } from "./GeometrySnapGuides";

/** Two-dimensional coordinates in the geometry frame. */
type Point = { x: number; y: number };

function HandleBackground({
  location,
  color,
  radius,
  active,
  label
}: {
  location: Point;
  color: string;
  radius: number;
  active: boolean;
  label: string;
}) {
  return (
    <circle
      data-handle-background={label}
      cx={location.x}
      cy={location.y}
      r={radius}
      fill={color}
      fillOpacity={active ? 0.3 : 0.1}
      stroke="black"
      strokeOpacity={active ? 0.6 : 0.25}
      strokeWidth={0.025}
      pointerEvents="none"
      aria-hidden="true"
    />
  );
}

/**
 * Renders a pointer handle with an icon and cursor for its allowed movement.
 * @param props - Handle location, freedom, drag state, and pointer callback.
 * @returns An SVG group containing the handle and its movement icon.
 */
export function GeometryHandle({
  label,
  location,
  freedom,
  mode,
  componentPrefix,
  origin,
  heading,
  frame,
  active,
  busy,
  begin,
  nudge
}: {
  label: string;
  location: Point;
  freedom: Freedom;
  mode: Drag["mode"];
  componentPrefix: string;
  origin: Point;
  heading: number;
  frame: RefObject<SVGGElement | null>;
  active: RefObject<Drag | null>;
  busy: boolean;
  /**
   * Starts a drag from this handle.
   * @param event - Pointer-down event on the handle.
   * @param mode - Geometry operation for the drag.
   * @param prefix - Prefix for position or heading component IDs.
   * @param origin - Center used for rotation in geometry coordinates.
   * @returns Nothing.
   */
  begin: (
    event: React.PointerEvent<SVGCircleElement>,
    mode: Drag["mode"],
    prefix: string,
    origin: Point
  ) => void;
  /**
   * Adjusts this handle using the keyboard.
   * @param event - Keyboard event on the handle.
   * @param mode - Geometry operation represented by the handle.
   * @param prefix - Prefix for position or heading component IDs.
   * @param location - Handle position in the geometry frame.
   * @param origin - Center used for rotation in geometry coordinates.
   * @returns Nothing.
   */
  nudge: (
    event: React.KeyboardEvent<SVGCircleElement>,
    mode: Drag["mode"],
    prefix: string,
    location: Point,
    origin: Point
  ) => void;
}) {
  const [focused, setFocused] = useState(false);
  const [hovered, setHovered] = useState(false);
  const [dragging, setDragging] = useState(false);
  const [shift, setShift] = useState(false);
  const dragGuide = useRef<{ location: Point; origin: Point } | null>(null);
  const interacting = focused || hovered || dragging;
  const enabled = freedom !== "locked";
  useLayoutEffect(() => {
    if (!hovered && !dragging) return;
    function updateShift(event: KeyboardEvent) {
      if (event.key === "Shift") setShift(event.type === "keydown");
    }
    function clearShift() {
      setShift(false);
    }
    window.addEventListener("keydown", updateShift);
    window.addEventListener("keyup", updateShift);
    window.addEventListener("blur", clearShift);
    return () => {
      window.removeEventListener("keydown", updateShift);
      window.removeEventListener("keyup", updateShift);
      window.removeEventListener("blur", clearShift);
    };
  }, [hovered, dragging]);
  const guide =
    dragging && dragGuide.current ? dragGuide.current : { location, origin };
  const color = enabled ? "var(--select-yellow, #f3d54e)" : "#777";
  let angle = 0;
  if (freedom === "rotation") {
    angle = Math.atan2(location.y - origin.y, location.x - origin.x);
  } else if (mode === "size.x" || mode === "radius") {
    angle = heading;
  } else if (mode === "size.y") {
    angle = heading + Math.PI / 2;
  } else if (freedom === "y") {
    angle = Math.PI / 2;
  }
  const directional = freedom === "x" || freedom === "y";
  /**
   * Chooses a screen-space cursor for the current handle direction.
   * @returns A CSS cursor name matching the available movement.
   */
  const cursor = () => {
    if (!enabled) {
      return "not-allowed";
    }
    if (!directional) {
      return "grab";
    }
    const matrix = frame.current?.getScreenCTM();
    const x = Math.cos(angle);
    const y = Math.sin(angle);
    const screenX = matrix ? matrix.a * x + matrix.c * y : x;
    const screenY = matrix ? matrix.b * x + matrix.d * y : y;
    const length = Math.hypot(screenX, screenY);
    if (length === 0) {
      return "grab";
    }
    // Allow only floating-point roundoff, not visibly diagonal movement.
    if (Math.abs(screenY) / length < 1e-10) {
      return "ew-resize";
    }
    if (Math.abs(screenX) / length < 1e-10) {
      return "ns-resize";
    }
    return "grab";
  };
  const arrow =
    "M -.085 0 L -.045 -.035 V -.012 H .045 V -.035 L .085 0 L .045 .035 V .012 H -.045 V .035 Z";

  return (
    <g key={label}>
      {enabled && !busy && shift && (hovered || dragging) && (
        <GeometrySnapGuide freedom={freedom} mode={mode} {...guide} />
      )}
      {focused && enabled && (
        <circle
          cx={location.x}
          cy={location.y}
          r={0.17}
          fill="none"
          stroke="white"
          strokeWidth={0.025}
          pointerEvents="none"
          aria-hidden="true"
          data-geometry-handle-focus={label}
        />
      )}
      <HandleBackground
        location={location}
        color={color}
        radius={0.12}
        active={interacting}
        label={label}
      />
      <circle
        role="group"
        aria-roledescription="geometry handle"
        aria-label={label}
        aria-disabled={!enabled || busy}
        aria-description={
          freedom === "rotation"
            ? "Hold Shift while dragging to snap to 5 degrees. Use arrow keys to adjust; Shift increases and Alt decreases the step."
            : freedom === "xy"
              ? "Hold Shift while dragging to constrain movement to an axis. Use arrow keys to adjust; Shift increases and Alt decreases the step."
              : "Use arrow keys to adjust. Shift increases and Alt decreases the step."
        }
        aria-keyshortcuts="ArrowLeft ArrowRight ArrowUp ArrowDown"
        tabIndex={enabled && !busy ? 0 : -1}
        data-geometry-handle={label}
        data-degrees-of-freedom={freedom}
        cx={location.x}
        cy={location.y}
        r={0.12}
        fill="transparent"
        pointerEvents="fill"
        style={{ cursor: cursor(), touchAction: "none", outline: "none" }}
        onFocus={() => setFocused(true)}
        onBlur={() => setFocused(false)}
        onKeyDown={(event) => {
          if (enabled && !busy) {
            nudge(event, mode, componentPrefix, location, origin);
          }
        }}
        onPointerEnter={(event) => {
          setHovered(true);
          setShift(event.shiftKey);
          event.currentTarget.style.cursor = cursor();
        }}
        onPointerLeave={() => setHovered(false)}
        onPointerMove={(event) => {
          setShift(event.shiftKey);
          event.currentTarget.style.cursor =
            active.current?.pointerId === event.pointerId && cursor() === "grab"
              ? "grabbing"
              : cursor();
        }}
        onPointerDown={(event) => {
          if (enabled && !busy) {
            begin(event, mode, componentPrefix, origin);
            if (active.current?.pointerId === event.pointerId) {
              dragGuide.current = { location, origin };
              setShift(event.shiftKey);
              setDragging(true);
            }
            if (
              active.current?.pointerId === event.pointerId &&
              cursor() === "grab"
            ) {
              event.currentTarget.style.cursor = "grabbing";
            }
          } else {
            event.stopPropagation();
          }
        }}
        onPointerUp={(event) => {
          setDragging(false);
          event.currentTarget.style.cursor = cursor();
        }}
        onPointerCancel={(event) => {
          setDragging(false);
          event.currentTarget.style.cursor = cursor();
        }}
        onLostPointerCapture={() => setDragging(false)}
        onClick={(event) => event.stopPropagation()}
      />
      <g
        data-geometry-handle-icon={label}
        transform={`translate(${location.x} ${location.y}) rotate(${(angle * 180) / Math.PI})`}
        fill="none"
        stroke={color}
        strokeWidth={0.018}
        strokeLinecap="round"
        strokeLinejoin="round"
        opacity={interacting ? 1 : 0.45}
        style={{ filter: "drop-shadow(0 0 1px black)" }}
        pointerEvents="none"
        aria-hidden="true"
      >
        {directional && <path d={arrow} fill={color} stroke="none" />}
        {freedom === "xy" && (
          // Draw arrows for both x and y directions to indicate free movement in the plane.
          <>
            <path d={arrow} fill={color} stroke="none" />
            <path d={arrow} fill={color} stroke="none" transform="rotate(90)" />
          </>
        )}
        {freedom === "rotation" && (
          <>
            <path
              data-rotation-arrow
              d="M -.075 0 H .065 M .035 -.03 L .075 0 L .035 .03"
            />
            <path data-rotation-arc d="M -.02 -.065 Q .035 0 -.02 .065" />
          </>
        )}
        {freedom === "locked" && (
          // Draw a padlock shape to indicate that the handle is locked.
          <>
            <path d="M -.045 -.045 H .045 V .025 H -.045 Z" />
            <path d="M -.03 .025 V .045 A .03 .03 0 0 0 .03 .045 V .025" />
          </>
        )}
      </g>
    </g>
  );
}

/**
 * Renders an accessible polygon insertion or removal control.
 * @param props - Action kind, index, location, edit state, and callbacks.
 * @returns An SVG group containing the polygon action control.
 */
export function PolygonAction({
  kind,
  index,
  x,
  y,
  action,
  geometry,
  editable,
  onError
}: {
  kind: "edge" | "remove";
  index: number;
  x: number;
  y: number;
  /**
   * Applies an insertion or removal action.
   * @param geometry - Analysis the action applies to.
   * @param index - Zero-based edge or vertex index.
   * @returns A promise that resolves when the action finishes.
   */
  action: (geometry: GeometryHandleAnalysis, index: number) => Promise<void>;
  geometry: GeometryHandleAnalysis;
  editable: boolean;
  /**
   * Receives an asynchronous action failure.
   * @param error - Error or other rejected value.
   * @returns Nothing.
   */
  onError: (error: unknown) => void;
}) {
  const [focused, setFocused] = useState(false);
  const [hovered, setHovered] = useState(false);
  const key = `${kind}.${index}`;
  let fill = "#777";
  if (editable && kind === "edge") {
    fill = "var(--select-yellow, #f3d54e)";
  } else if (editable && kind === "remove") {
    fill = "#ef7770";
  }
  /**
   * Invokes the action only when editable and reports asynchronous errors.
   * @returns Nothing; failures are forwarded to the error callback.
   */
  const perform = () => {
    if (editable) {
      void Promise.resolve()
        .then(() => action(geometry, index))
        .catch(onError);
    }
  };
  return (
    <g key={key}>
      {/* Render a focus indicator circle when the handle is focused*/}
      {focused && (
        <circle
          cx={x}
          cy={y}
          r={0.15}
          fill="none"
          stroke="white"
          strokeWidth={0.025}
          pointerEvents="none"
          aria-hidden="true"
          data-polygon-edge-focus={kind === "edge" ? index : undefined}
          data-polygon-remove-focus={kind === "remove" ? index : undefined}
        />
      )}
      <HandleBackground
        location={{ x, y }}
        color={fill}
        radius={0.1}
        active={hovered || focused}
        label={key}
      />
      {/* The main interactive circle for the polygon action (either adding or removing a vertex) */}
      <circle
        cx={x}
        cy={y}
        r={0.1}
        fill="transparent"
        pointerEvents="fill"
        role="button"
        tabIndex={editable ? 0 : -1}
        aria-label={
          kind === "edge"
            ? `Add vertex on edge ${index + 1}`
            : `Remove vertex ${index + 1}`
        }
        aria-disabled={!editable}
        data-polygon-edge={kind === "edge" ? index : undefined}
        data-polygon-remove={kind === "remove" ? index : undefined}
        style={{
          cursor: editable ? "pointer" : "not-allowed",
          outline: "none"
        }}
        onFocus={() => setFocused(true)}
        onBlur={() => setFocused(false)}
        onPointerEnter={() => setHovered(true)}
        onPointerLeave={() => setHovered(false)}
        onPointerDown={(event) => event.stopPropagation()}
        onClick={(event) => {
          event.stopPropagation();
          perform();
        }}
        onKeyDown={(event) => {
          if (event.key === "Enter" || event.key === " ") {
            event.preventDefault();
            event.stopPropagation();
            perform();
          }
        }}
      />
      {/* Render the visual indicator for the polygon action (cross for edge, horizontal line for remove) */}
      <path
        data-polygon-action-icon={key}
        d={
          kind === "edge"
            ? `M ${x - 0.045} ${y} H ${x + 0.045} M ${x} ${y - 0.045} V ${y + 0.045}`
            : `M ${x - 0.045} ${y} H ${x + 0.045}`
        }
        stroke={fill}
        strokeWidth={0.02}
        strokeLinecap="round"
        opacity={hovered || focused ? 1 : 0.45}
        style={{ filter: "drop-shadow(0 0 1px black)" }}
        pointerEvents="none"
        aria-hidden="true"
      />
    </g>
  );
}
