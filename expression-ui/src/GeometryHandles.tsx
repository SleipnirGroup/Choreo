import { useLayoutEffect, useRef, useState, type RefObject } from "react";
import type {
  GeometryComponentEdit,
  GeometryHandles as GeometryHandleAnalysis
} from "@choreo/expression-types";
import { GeometryHandle, PolygonAction } from "./GeometryHandleControls";
import GeometryHandleShape, {
  axisFreedom,
  type Freedom
} from "./GeometryHandleShapes";
import {
  component,
  componentValue,
  dragEdits,
  type Drag
} from "./geometryDrag";

/** Host-provided geometry analysis, SVG frame, and edit callbacks. */
export interface GeometryHandlesProps {
  /** Analysis whose component values and handle ID are used for this overlay. */
  geometry: GeometryHandleAnalysis;
  /** SVG group defining the geometry coordinate frame. */
  frame: RefObject<SVGGElement | null>;
  /** Whether the host currently permits geometry edits. */
  editable: boolean;
  /**
   * Commits component edits against the analysis captured at drag start.
   * @param geometry - Analysis captured at drag start.
   * @param edits - Component edits to commit.
   * @returns A promise that resolves when the commit finishes.
   */
  onCommit: (
    geometry: GeometryHandleAnalysis,
    edits: GeometryComponentEdit[]
  ) => Promise<void>;
  /**
   * Inserts a vertex on a polygon edge.
   * @param geometry - Polygon analysis the action applies to.
   * @param edgeIndex - Zero-based edge index.
   * @returns A promise that resolves when insertion finishes.
   */
  onInsertVertex?: (
    geometry: GeometryHandleAnalysis,
    edgeIndex: number
  ) => Promise<void>;
  /**
   * Removes a polygon vertex.
   * @param geometry - Polygon analysis the action applies to.
   * @param vertexIndex - Zero-based vertex index.
   * @returns A promise that resolves when removal finishes.
   */
  onRemoveVertex?: (
    geometry: GeometryHandleAnalysis,
    vertexIndex: number
  ) => Promise<void>;
  /**
   * Receives the current temporary component edits.
   * @param edits - Preview edits, or an empty array after cancellation or commit.
   * @returns Nothing.
   */
  onPreview?: (edits: GeometryComponentEdit[]) => void;
  /**
   * Receives errors from asynchronous edit callbacks.
   * @param error - Error or other rejected value.
   * @returns Nothing.
   */
  onError: (error: unknown) => void;
}

/**
 * Renders geometry handles and previews pointer drags before committing edits.
 * The host must reject edits if the expression has changed since analysis.
 * @param props - Analysis, geometry frame, and host edit callbacks.
 * @returns An SVG group containing interactive geometry controls.
 */
export default function GeometryHandles({
  geometry,
  frame,
  editable,
  onCommit,
  onInsertVertex,
  onRemoveVertex,
  onPreview,
  onError
}: GeometryHandlesProps) {
  const active = useRef<Drag | null>(null);
  const capture = useRef<SVGCircleElement | null>(null);
  const committing = useRef(false);
  const [preview, setPreview] = useState<GeometryComponentEdit[]>([]);
  const previewCallback = useRef(onPreview);
  previewCallback.current = onPreview;

  useLayoutEffect(() => {
    previewCallback.current?.(preview);
  }, [preview]);
  useLayoutEffect(() => {
    return () => {
      previewCallback.current?.([]);
    };
  }, []);

  /**
   * Cancels the active drag, releases pointer capture, and clears its preview.
   * @returns Nothing.
   */
  function cancel() {
    const drag = active.current;
    active.current = null;
    if (drag && capture.current?.hasPointerCapture(drag.pointerId)) {
      capture.current.releasePointerCapture(drag.pointerId);
    }
    capture.current = null;
    setPreview([]);
  }

  useLayoutEffect(() => {
    cancel();
  }, [geometry]);

  useLayoutEffect(() => {
    if (!editable && !committing.current) {
      cancel();
    }
  }, [editable]);

  /**
   * Reads the current component value.
   * @param id - Analyzed component ID.
   * @returns The preview value if present, otherwise the analyzed value.
   * @throws If the component is absent from both preview and analysis.
   */
  const value = (id: string) =>
    preview.find((edit) => edit.id === id)?.value ??
    componentValue(geometry.components, id);
  /**
   * Combines host editability with the analyzed component's editability.
   * @param id - Component ID to check.
   * @returns True if both host and analysis permit the edit.
   */
  const canEdit = (id: string) =>
    (editable || committing.current) &&
    Boolean(component(geometry.components, id)?.editable);
  const headingId =
    geometry.type === "Rectangle" ||
    geometry.type === "Ellipse" ||
    geometry.representation === "regular-polygon-inscribed-circle" ||
    geometry.representation === "regular-polygon-circumscribed-circle"
      ? "center.heading"
      : "heading";
  const heading = component(geometry.components, headingId)
    ? value(headingId)
    : 0;

  /**
   * Converts pointer coordinates to the geometry frame.
   * @param event - Pointer event whose screen position is converted.
   * @returns The frame-relative point, or null if the SVG frame is unavailable.
   */
  function coordinates(event: React.PointerEvent<SVGElement>) {
    const svg = event.currentTarget.ownerSVGElement;
    const matrix = frame.current?.getScreenCTM();
    if (!svg || !matrix) {
      return null;
    }
    const position = svg.createSVGPoint();
    position.x = event.clientX;
    position.y = event.clientY;
    return position.matrixTransform(matrix.inverse());
  }

  /**
   * Captures the initial pointer and geometry state for a drag.
   * @param event - Pointer-down event on the handle.
   * @param mode - Geometry operation for this drag.
   * @param componentPrefix - Prefix for position or heading component IDs.
   * @param origin - Center used for rotation in geometry coordinates.
   * @returns Nothing.
   */
  function begin(
    event: React.PointerEvent<SVGCircleElement>,
    mode: Drag["mode"],
    componentPrefix: string,
    origin: { x: number; y: number }
  ) {
    if (
      !editable ||
      committing.current ||
      active.current ||
      event.button !== 0
    ) {
      return;
    }
    const start = coordinates(event);
    if (!start) {
      return;
    }
    event.preventDefault();
    event.stopPropagation();
    event.currentTarget.setPointerCapture(event.pointerId);
    capture.current = event.currentTarget;
    active.current = {
      pointerId: event.pointerId,
      geometry,
      mode,
      prefix: componentPrefix,
      start,
      center: origin,
      heading,
      edits: []
    };
  }

  /**
   * Updates the active drag's component preview.
   * @param event - Pointer-move event on the geometry group.
   * @returns Nothing.
   */
  function move(event: React.PointerEvent<SVGGElement>) {
    const drag = active.current;
    const current = coordinates(event);
    if (!editable || !drag || drag.pointerId !== event.pointerId || !current) {
      return;
    }
    const edits = dragEdits(drag, current);
    drag.edits = edits;
    setPreview(edits);
  }

  /**
   * Commits nonempty edits when the active pointer is released.
   * @param event - Pointer-up event on the geometry group.
   * @returns Nothing; commit errors are reported through the host callback.
   */
  function end(event: React.PointerEvent<SVGGElement>) {
    const drag = active.current;
    if (!drag || drag.pointerId !== event.pointerId) {
      return;
    }
    active.current = null;
    capture.current = null;
    if (!editable || drag.edits.length === 0) {
      setPreview([]);
      return;
    }
    commit(drag);
  }

  /**
   * Commits edits using their captured analysis and reports any failure.
   * @param drag - Snapshot and edits produced by a pointer or keyboard action.
   * @returns Nothing; the preview clears when the commit settles.
   */
  function commit(drag: Drag) {
    committing.current = true;
    void Promise.resolve()
      .then(() => onCommit(drag.geometry, drag.edits))
      .catch(onError)
      .finally(() => {
        committing.current = false;
        setPreview([]);
      });
  }

  /**
   * Converts an arrow-key adjustment into drag edits and commits them.
   * @param event - Keyboard event on the geometry handle.
   * @param mode - Geometry operation represented by the handle.
   * @param prefix - Prefix for position or heading component IDs.
   * @param location - Handle position in the geometry frame.
   * @param origin - Center used for rotation in geometry coordinates.
   * @returns Nothing; unsupported keys and unavailable edits are ignored.
   */
  function nudge(
    event: React.KeyboardEvent<SVGCircleElement>,
    mode: Drag["mode"],
    prefix: string,
    location: { x: number; y: number },
    origin: { x: number; y: number }
  ) {
    const directions: Record<string, { x: number; y: number }> = {
      ArrowLeft: { x: -1, y: 0 },
      ArrowRight: { x: 1, y: 0 },
      ArrowDown: { x: 0, y: -1 },
      ArrowUp: { x: 0, y: 1 }
    };
    const direction = directions[event.key];
    if (!direction || event.ctrlKey || event.metaKey || !editable) {
      return;
    }
    event.preventDefault();
    event.stopPropagation();
    if (active.current || committing.current) {
      return;
    }
    const factor = (event.shiftKey ? 10 : 1) * (event.altKey ? 0.1 : 1);
    const drag: Drag = {
      pointerId: -1,
      geometry,
      mode,
      prefix,
      start: location,
      center: origin,
      heading,
      edits: []
    };
    let current: { x: number; y: number };
    if (mode === "heading" || mode === "polygon-heading") {
      const angle = (direction.x || direction.y) * (Math.PI / 36) * factor;
      const x = location.x - origin.x;
      const y = location.y - origin.y;
      current = {
        x: origin.x + x * Math.cos(angle) - y * Math.sin(angle),
        y: origin.y + x * Math.sin(angle) + y * Math.cos(angle)
      };
    } else if (mode === "size.x" || mode === "size.y" || mode === "radius") {
      const delta = (direction.x || direction.y) * 0.1 * factor;
      const angle = heading + (mode === "size.y" ? Math.PI / 2 : 0);
      current = {
        x: location.x + delta * Math.cos(angle),
        y: location.y + delta * Math.sin(angle)
      };
    } else {
      current = {
        x: location.x + direction.x * 0.1 * factor,
        y: location.y + direction.y * 0.1 * factor
      };
    }
    drag.edits = dragEdits(drag, current);
    if (drag.edits.length > 0) {
      setPreview(drag.edits);
      commit(drag);
    }
  }

  /**
   * Creates an interactive handle bound to the current drag state.
   * @param label - Accessible handle label.
   * @param location - Handle position in the geometry frame.
   * @param freedom - Allowed movement for the handle.
   * @param mode - Operation to start when dragged.
   * @param componentPrefix - Prefix for position or heading component IDs.
   * @param origin - Center used for rotation in geometry coordinates.
   * @returns The handle element.
   */
  function handle(
    label: string,
    location: { x: number; y: number },
    freedom: Freedom,
    mode: Drag["mode"],
    componentPrefix: string,
    origin: { x: number; y: number }
  ) {
    return (
      <GeometryHandle
        key={label}
        busy={committing.current}
        {...{
          label,
          location,
          freedom,
          mode,
          componentPrefix,
          origin,
          heading,
          frame,
          active,
          begin,
          nudge
        }}
      />
    );
  }

  /**
   * Creates an insertion or removal control for a polygon.
   * @param kind - Whether the control inserts or removes a vertex.
   * @param index - Zero-based edge or vertex index.
   * @param x - Control x coordinate in the geometry frame.
   * @param y - Control y coordinate in the geometry frame.
   * @param action - Callback invoked with the analysis and index.
   * @returns The polygon action element.
   */
  function polygonAction(
    kind: "edge" | "remove",
    index: number,
    x: number,
    y: number,
    action: (geometry: GeometryHandleAnalysis, index: number) => Promise<void>
  ) {
    return (
      <PolygonAction
        key={`${kind}.${index}`}
        {...{ kind, index, x, y, action, geometry, editable, onError }}
      />
    );
  }

  /**
   * Determines editable position axes for a component ID prefix.
   * @param id - Prefix shared by the x and y component IDs.
   * @returns The resulting positional movement freedom.
   */
  const positionFreedom = (id: string): Freedom => {
    const x = canEdit(id + "x");
    const y = canEdit(id + "y");
    return axisFreedom(x, y);
  };

  return (
    <g
      data-geometry-overlay={geometry.type}
      onPointerMove={move}
      onPointerUp={end}
      onPointerCancel={(event) => {
        if (active.current?.pointerId === event.pointerId) {
          cancel();
        }
      }}
    >
      <GeometryHandleShape
        geometry={geometry}
        value={value}
        canEdit={canEdit}
        hasComponent={(id) => Boolean(component(geometry.components, id))}
        positionFreedom={positionFreedom}
        handle={handle}
        polygonAction={polygonAction}
        onInsertVertex={onInsertVertex}
        onRemoveVertex={onRemoveVertex}
      />
    </g>
  );
}
