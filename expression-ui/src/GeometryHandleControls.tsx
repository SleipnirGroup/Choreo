import { useState, type RefObject } from "react";
import type { GeometryHandles as GeometryHandleAnalysis } from "@choreo/expression-types";
import type { Drag } from "./geometryDrag";
import type { Freedom } from "./GeometryHandleShapes";

/** Two-dimensional coordinates in the geometry frame. */
type Point = { x: number; y: number };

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
  const enabled = freedom !== "locked";
  let angle = 0;
  if (mode === "size.x" || mode === "radius") {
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
      <circle
        role="group"
        aria-roledescription="geometry handle"
        aria-label={label}
        aria-disabled={!enabled || busy}
        aria-description="Use arrow keys to adjust. Shift increases and Alt decreases the step."
        aria-keyshortcuts="ArrowLeft ArrowRight ArrowUp ArrowDown"
        tabIndex={enabled && !busy ? 0 : -1}
        data-geometry-handle={label}
        data-degrees-of-freedom={freedom}
        cx={location.x}
        cy={location.y}
        r={0.12}
        fill={enabled ? "var(--select-yellow, #f3d54e)" : "#777"}
        stroke="black"
        strokeWidth={0.025}
        style={{ cursor: cursor(), touchAction: "none", outline: "none" }}
        onFocus={() => setFocused(true)}
        onBlur={() => setFocused(false)}
        onKeyDown={(event) => {
          if (enabled && !busy) {
            nudge(event, mode, componentPrefix, location, origin);
          }
        }}
        onPointerEnter={(event) => {
          event.currentTarget.style.cursor = cursor();
        }}
        onPointerMove={(event) => {
          event.currentTarget.style.cursor =
            active.current?.pointerId === event.pointerId && cursor() === "grab"
              ? "grabbing"
              : cursor();
        }}
        onPointerDown={(event) => {
          if (enabled && !busy) {
            begin(event, mode, componentPrefix, origin);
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
          event.currentTarget.style.cursor = cursor();
        }}
        onPointerCancel={(event) => {
          event.currentTarget.style.cursor = cursor();
        }}
        onClick={(event) => event.stopPropagation()}
      />
      <g
        transform={`translate(${location.x} ${location.y}) rotate(${(angle * 180) / Math.PI})`}
        fill="none"
        stroke="black"
        strokeWidth={0.018}
        strokeLinecap="round"
        strokeLinejoin="round"
        pointerEvents="none"
        aria-hidden="true"
      >
        {directional && <path d={arrow} fill="black" stroke="none" />}
        {freedom === "xy" && (
          // Draw arrows for both x and y directions to indicate free movement in the plane.
          <>
            <path d={arrow} fill="black" stroke="none" />
            <path d={arrow} fill="black" stroke="none" transform="rotate(90)" />
          </>
        )}
        {freedom === "rotation" && (
          // Draw a circular arrow to indicate rotational freedom.
          <>
            <path d="M .058 0 A .058 .058 0 1 1 0 -.058" />
            <path
              d="M .028 -.058 L -.012 -.082 L -.012 -.034 Z"
              fill="black"
              stroke="none"
            />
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
      {/* The main interactive circle for the polygon action (either adding or removing a vertex) */}
      <circle
        cx={x}
        cy={y}
        r={0.1}
        fill={fill}
        stroke="black"
        strokeWidth={0.025}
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
        d={
          kind === "edge"
            ? `M ${x - 0.045} ${y} H ${x + 0.045} M ${x} ${y - 0.045} V ${y + 0.045}`
            : `M ${x - 0.045} ${y} H ${x + 0.045}`
        }
        stroke="black"
        strokeWidth={0.02}
        strokeLinecap="round"
        pointerEvents="none"
        aria-hidden="true"
      />
    </g>
  );
}
