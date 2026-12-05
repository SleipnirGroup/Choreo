import type {
  GeometryComponent,
  GeometryComponentEdit,
  GeometryHandles as GeometryHandleAnalysis
} from "@choreo/expression-types";

/** Geometry operation represented by a dragged handle. */
export type DragMode =
  | "position"
  | "heading"
  | "polygon-position"
  | "polygon-heading"
  | "size.x"
  | "size.y"
  | "radius";

/** Two-dimensional coordinates in the geometry frame. */
type Point = { x: number; y: number };

/**
 * Rounds a dragged geometry value to 0.0001 meters or radians.
 * @param value - Component value in SI units.
 * @returns The rounded value without negative zero.
 */
export function roundGeometryDragValue(value: number): number {
  const rounded = Number(value.toFixed(4));
  return rounded === 0 ? 0 : rounded;
}

/** Snapshot and accumulated edits for one active pointer drag. */
export interface Drag {
  /** Pointer captured for this drag. */
  pointerId: number;
  /** Analysis captured when the drag began. */
  geometry: GeometryHandleAnalysis;
  /** Operation to calculate from pointer movement. */
  mode: DragMode;
  /** Component ID prefix for position or heading edits. */
  prefix: string;
  /** Initial pointer position in the geometry frame. */
  start: Point;
  /** Center of rotation or the dragged shape. */
  center: Point;
  /** Shape heading in radians at drag start. */
  heading: number;
  /** Latest preview edits, relative to the captured analysis. */
  edits: GeometryComponentEdit[];
}

/**
 * Finds a component by ID.
 * @param components - Analyzed geometry components to search.
 * @param id - Component ID to find.
 * @returns The matching component, or undefined if absent.
 */
export function component(components: GeometryComponent[], id: string) {
  return components.find((entry) => entry.id === id);
}

/**
 * Reads a required component's value.
 * @param components - Analyzed geometry components to search.
 * @param id - Component ID to read.
 * @returns The component's numeric value.
 * @throws If the component is absent.
 */
export function componentValue(components: GeometryComponent[], id: string) {
  const found = component(components, id);
  if (!found) {
    throw new Error(`Missing geometry component: ${id}`);
  }
  return found.value;
}

/**
 * Lists polygon vertex ID prefixes in component order.
 * @param components - Analyzed geometry components to inspect.
 * @returns Vertex prefixes such as "vertex.0." in their existing order.
 */
export function vertexPrefixes(components: GeometryComponent[]) {
  return components
    .filter((entry) => /^vertex\.\d+\.x$/.test(entry.id))
    .map((entry) => entry.id.slice(0, -"x".length));
}

/**
 * Reads a component value from the analysis captured at drag start.
 * @param drag - Active drag with its original geometry analysis.
 * @param id - Component ID to read.
 * @returns The original numeric value.
 * @throws If the component is absent.
 */
function original(drag: Drag, id: string) {
  return componentValue(drag.geometry.components, id);
}

/**
 * Checks the captured analysis for component editability.
 * @param drag - Active drag with its original geometry analysis.
 * @param id - Component ID to check.
 * @returns True if the component exists and is editable.
 */
function allowed(drag: Drag, id: string) {
  return Boolean(component(drag.geometry.components, id)?.editable);
}

/**
 * Translates each editable position axis by the pointer displacement.
 * @param drag - Initial pointer position and analyzed components.
 * @param current - Current pointer position in the geometry frame.
 * @returns Edits for editable axes with nonzero displacement.
 */
function positionEdits(drag: Drag, current: Point): GeometryComponentEdit[] {
  const edits: GeometryComponentEdit[] = [];
  for (const [axis, delta] of [
    ["x", current.x - drag.start.x],
    ["y", current.y - drag.start.y]
  ] as const) {
    const entry = component(drag.geometry.components, drag.prefix + axis);
    if (entry?.editable && delta !== 0) {
      edits.push({ id: entry.id, value: entry.value + delta });
    }
  }
  return edits;
}

/**
 * Translates a polygon only along axes editable on every vertex.
 * @param drag - Initial pointer position and polygon analysis.
 * @param current - Current pointer position in the geometry frame.
 * @returns Vertex edits for movable axes with nonzero displacement.
 */
function polygonPositionEdits(
  drag: Drag,
  current: Point
): GeometryComponentEdit[] {
  const edits: GeometryComponentEdit[] = [];
  const vertices = vertexPrefixes(drag.geometry.components);
  for (const [axis, delta] of [
    ["x", current.x - drag.start.x],
    ["y", current.y - drag.start.y]
  ] as const) {
    if (delta !== 0 && vertices.every((id) => allowed(drag, id + axis))) {
      for (const vertex of vertices) {
        const entry = component(drag.geometry.components, vertex + axis)!;
        edits.push({ id: entry.id, value: entry.value + delta });
      }
    }
  }
  return edits;
}

/**
 * Calculates the normalized angular displacement around the drag center.
 * @param drag - Initial pointer position and rotation center.
 * @param current - Current pointer position in the geometry frame.
 * @returns Signed angular displacement in radians.
 */
function rotationDelta(drag: Drag, current: Point) {
  const startAngle = Math.atan2(
    drag.start.y - drag.center.y,
    drag.start.x - drag.center.x
  );
  const endAngle = Math.atan2(
    current.y - drag.center.y,
    current.x - drag.center.x
  );
  return Math.atan2(
    Math.sin(endAngle - startAngle),
    Math.cos(endAngle - startAngle)
  );
}

/**
 * Applies the angular displacement to a heading component.
 * @param drag - Initial pointer position and heading analysis.
 * @param current - Current pointer position in the geometry frame.
 * @returns A heading edit, or an empty array for zero displacement.
 */
function headingEdits(drag: Drag, current: Point): GeometryComponentEdit[] {
  const delta = rotationDelta(drag, current);
  if (delta === 0) {
    return [];
  }
  const entry = component(drag.geometry.components, drag.prefix + "heading")!;
  return [{ id: entry.id, value: entry.value + delta }];
}

/**
 * Rotates all vertices around the drag center when both axes are editable.
 * @param drag - Initial pointer position, center, and polygon analysis.
 * @param current - Current pointer position in the geometry frame.
 * @returns Vertex coordinate edits, or an empty array if rotation is unavailable.
 */
function polygonHeadingEdits(
  drag: Drag,
  current: Point
): GeometryComponentEdit[] {
  const delta = rotationDelta(drag, current);
  if (delta === 0) {
    return [];
  }
  const vertices = vertexPrefixes(drag.geometry.components);
  if (
    !vertices.every((id) => allowed(drag, id + "x") && allowed(drag, id + "y"))
  ) {
    return [];
  }
  const edits: GeometryComponentEdit[] = [];
  const cosine = Math.cos(delta);
  const sine = Math.sin(delta);
  for (const vertex of vertices) {
    const xComponent = component(drag.geometry.components, vertex + "x")!;
    const yComponent = component(drag.geometry.components, vertex + "y")!;
    const x = xComponent.value - drag.center.x;
    const y = yComponent.value - drag.center.y;
    edits.push({
      id: xComponent.id,
      value: drag.center.x + x * cosine - y * sine
    });
    edits.push({
      id: yComponent.id,
      value: drag.center.y + x * sine + y * cosine
    });
  }
  return edits;
}

/**
 * Resizes a shape along its rotated local axis, respecting minimum sizes.
 * @param drag - Initial pointer position, heading, and shape analysis.
 * @param current - Current pointer position in the geometry frame.
 * @param mode - Size axis or radius component to change.
 * @returns A size edit, or an empty array for zero displacement.
 */
function sizeEdits(
  drag: Drag,
  current: Point,
  mode: "size.x" | "size.y" | "radius"
): GeometryComponentEdit[] {
  const dx = current.x - drag.start.x;
  const dy = current.y - drag.start.y;
  const localX = dx * Math.cos(drag.heading) + dy * Math.sin(drag.heading);
  const localY = -dx * Math.sin(drag.heading) + dy * Math.cos(drag.heading);
  const delta = mode === "size.y" ? localY : localX;
  if (delta === 0) {
    return [];
  }
  const scale = drag.geometry.type === "Rectangle" ? 2 : 1;
  const minimum =
    mode === "radius" || drag.geometry.type === "Ellipse" ? 0.001 : 0;
  return [
    {
      id: component(drag.geometry.components, mode)!.id,
      value: Math.max(minimum, original(drag, mode) + scale * delta)
    }
  ];
}

/**
 * Calculates edits from the original drag snapshot and current pointer point.
 * @param drag - Active drag including its mode and original geometry.
 * @param current - Current pointer position in the geometry frame.
 * @returns Component edits suitable for preview or commit.
 */
export function dragEdits(drag: Drag, current: Point): GeometryComponentEdit[] {
  let edits: GeometryComponentEdit[];
  switch (drag.mode) {
    case "position":
      edits = positionEdits(drag, current);
      break;
    case "polygon-position":
      edits = polygonPositionEdits(drag, current);
      break;
    case "heading":
      edits = headingEdits(drag, current);
      break;
    case "polygon-heading":
      edits = polygonHeadingEdits(drag, current);
      break;
    case "size.x":
    case "size.y":
    case "radius":
      edits = sizeEdits(drag, current, drag.mode);
      break;
  }
  return edits
    .map((edit) => ({ ...edit, value: roundGeometryDragValue(edit.value) }))
    .filter((edit) => edit.value !== original(drag, edit.id));
}
