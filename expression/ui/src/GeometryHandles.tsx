import type { RefObject } from "react";
import type {
  GeometryComponentEdit,
  GeometryHandles as GeometryHandleAnalysis
} from "@choreo/expression-types";
import { GeometryHandle, PolygonAction } from "./GeometryHandleControls";
import GeometryHandleShape, {
  axisFreedom,
  type Freedom
} from "./GeometryHandleShapes";
import { component, type Drag } from "./geometryDrag";
import { useGeometryHandleInteraction } from "./useGeometryHandleInteraction";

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
  const {
    active,
    committing,
    value,
    canEdit,
    heading,
    begin,
    move,
    end,
    cancel,
    nudge
  } = useGeometryHandleInteraction({
    geometry,
    frame,
    editable,
    onCommit,
    onPreview,
    onError
  });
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
