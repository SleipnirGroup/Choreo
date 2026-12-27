import type { ReactNode } from "react";
import type { GeometryHandles as GeometryHandleAnalysis } from "@choreo/expression-types";
import type { DragMode } from "./geometryDrag";
import { vertexPrefixes } from "./geometryDrag";

/** Two-dimensional coordinates in the geometry frame. */
type Point = { x: number; y: number };
/** Movement available to a handle, including rotation and locked states. */
export type Freedom = "locked" | "x" | "y" | "xy" | "rotation";

/**
 * Converts editable position axes into the corresponding handle freedom.
 * @param x - Whether the x coordinate is editable.
 * @param y - Whether the y coordinate is editable.
 * @returns The allowed positional movement, or "locked" if neither is editable.
 */
export function axisFreedom(x: boolean, y: boolean): Freedom {
  if (x && y) {
    return "xy";
  }
  if (x) {
    return "x";
  }
  if (y) {
    return "y";
  }
  return "locked";
}

/**
 * Applies an insertion or removal action to an analyzed polygon.
 * @param geometry - Analysis the action applies to.
 * @param index - Zero-based edge or vertex index.
 * @returns A promise that resolves when the action finishes.
 */
type PolygonCallback = (
  geometry: GeometryHandleAnalysis,
  index: number
) => Promise<void>;

/** Geometry data and rendering callbacks shared by shape-specific overlays. */
export interface ShapeProps {
  /** Analysis for the shape being rendered. */
  geometry: GeometryHandleAnalysis;
  /**
   * Reads a component value.
   * @param id - Analyzed component ID.
   * @returns The current analyzed or previewed numeric value.
   */
  value: (id: string) => number;
  /**
   * Checks component editability.
   * @param id - Component ID to check.
   * @returns True if the component may be edited.
   */
  canEdit: (id: string) => boolean;
  /**
   * Checks component availability.
   * @param id - Component ID to check.
   * @returns True if the analyzed component exists.
   */
  hasComponent: (id: string) => boolean;
  /**
   * Determines position freedom for a component prefix.
   * @param prefix - Prefix such as "center.".
   * @returns The available position movement.
   */
  positionFreedom: (prefix: string) => Freedom;
  /**
   * Renders a draggable handle.
   * @param label - Accessible handle label.
   * @param location - Handle position in the geometry frame.
   * @param freedom - Allowed movement for the handle.
   * @param mode - Operation to start when dragged.
   * @param prefix - Prefix for position or heading component IDs.
   * @param origin - Center used for rotation in geometry coordinates.
   * @returns The rendered handle.
   */
  handle: (
    label: string,
    location: Point,
    freedom: Freedom,
    mode: DragMode,
    prefix: string,
    origin: Point
  ) => ReactNode;
  /**
   * Renders a polygon insertion or removal control.
   * @param kind - Whether the control inserts or removes a vertex.
   * @param index - Zero-based edge or vertex index.
   * @param x - Control x coordinate in the geometry frame.
   * @param y - Control y coordinate in the geometry frame.
   * @param action - Callback invoked with the analysis and index.
   * @returns The rendered polygon control.
   */
  polygonAction: (
    kind: "edge" | "remove",
    index: number,
    x: number,
    y: number,
    action: PolygonCallback
  ) => ReactNode;
  /**
   * Inserts a vertex on an edge.
   * @param geometry - Polygon analysis the action applies to.
   * @param index - Zero-based edge index.
   * @returns A promise that resolves when insertion finishes.
   */
  onInsertVertex?: PolygonCallback;
  /**
   * Removes a vertex.
   * @param geometry - Polygon analysis the action applies to.
   * @param index - Zero-based vertex index.
   * @returns A promise that resolves when removal finishes.
   */
  onRemoveVertex?: PolygonCallback;
}

/**
 * Renders a position handle for an unprefixed or prefixed coordinate pair.
 * @param props - Shape data and handle renderer.
 * @param center - Handle location in the geometry frame.
 * @param prefix - Prefix shared by the position component IDs.
 * @returns The rendered position handle.
 */
function position(props: ShapeProps, center: Point, prefix = "") {
  return props.handle(
    "Geometry position",
    center,
    props.positionFreedom(prefix),
    "position",
    prefix,
    center
  );
}

/**
 * Renders a heading handle when its component is present.
 * @param props - Shape data and handle renderer.
 * @param center - Center of rotation in the geometry frame.
 * @param point - Handle location in the geometry frame.
 * @param prefix - Prefix of the heading component ID.
 * @returns The rendered handle, or null if the heading component is absent.
 */
function heading(props: ShapeProps, center: Point, point: Point, prefix = "") {
  if (!props.hasComponent(prefix + "heading")) {
    return null;
  }
  return props.handle(
    "Geometry heading",
    point,
    props.canEdit(prefix + "heading") ? "rotation" : "locked",
    "heading",
    prefix,
    center
  );
}

/**
 * Calculates a handle location at an angle and distance from a center.
 * @param center - Center point in the geometry frame.
 * @param angle - Heading angle in radians.
 * @param radius - Distance from the center to the handle.
 * @returns The handle point in the geometry frame.
 */
function headingPoint(center: Point, angle: number, radius: number) {
  return {
    x: center.x + radius * Math.cos(angle),
    y: center.y + radius * Math.sin(angle)
  };
}

/**
 * Draws the translation guide from the origin to a position.
 * @param props - Geometry-frame position of the guide endpoint.
 * @returns An SVG line.
 */
function TranslationGuide({ center }: { center: Point }) {
  return (
    <line
      data-geometry-guide="translation"
      x1={0}
      y1={0}
      x2={center.x}
      y2={center.y}
      stroke="var(--select-yellow, #f3d54e)"
      strokeWidth={0.025}
      pointerEvents="none"
    />
  );
}

/**
 * Draws the reference direction and normalized angular sweep for a heading.
 * @param props - Rotation center, angle in radians, and handle point.
 * @returns An SVG group containing the rotation guides.
 */
function RotationGuide({
  center,
  angle,
  point
}: {
  center: Point;
  angle: number;
  point: Point;
}) {
  const radius = Math.hypot(point.x - center.x, point.y - center.y);
  const sweep = Math.atan2(Math.sin(angle), Math.cos(angle));
  return (
    <g
      stroke="var(--select-yellow, #f3d54e)"
      strokeWidth={0.025}
      pointerEvents="none"
    >
      <path
        data-geometry-guide="rotation-sector"
        d={`M ${center.x} ${center.y} L ${center.x + radius} ${center.y} A ${radius} ${radius} 0 0 ${sweep < 0 ? 0 : 1} ${point.x} ${point.y} Z`}
        fill="var(--select-yellow, #f3d54e)"
        fillOpacity={0.15}
        stroke="none"
      />
      <line
        data-geometry-guide="rotation-reference"
        x1={center.x}
        y1={center.y}
        x2={center.x + radius}
        y2={center.y}
        strokeDasharray="0.08 0.06"
        opacity={0.6}
      />
      <line
        data-geometry-guide="rotation"
        x1={center.x}
        y1={center.y}
        x2={point.x}
        y2={point.y}
      />
    </g>
  );
}

/**
 * Renders translation position controls and their guide.
 * @param props - Analyzed translation and handle renderers.
 * @returns The translation overlay elements.
 */
function TranslationHandles(props: ShapeProps) {
  const center = { x: props.value("x"), y: props.value("y") };
  return (
    <>
      <TranslationGuide center={center} />
      {position(props, center)}
    </>
  );
}

/**
 * Renders a rotation handle and its guide around the origin.
 * @param props - Analyzed rotation and handle renderers.
 * @returns The rotation overlay elements.
 */
function RotationHandles(props: ShapeProps) {
  const center = { x: 0, y: 0 };
  const angle = props.value("heading");
  const point = headingPoint(center, angle, 0.65);
  return (
    <>
      <RotationGuide center={center} angle={angle} point={point} />
      {heading(props, center, point)}
    </>
  );
}

/**
 * Renders transform translation and rotation controls with guides.
 * @param props - Analyzed transform and handle renderers.
 * @returns The transform overlay elements.
 */
function TransformHandles(props: ShapeProps) {
  const center = { x: props.value("x"), y: props.value("y") };
  const angle = props.value("heading");
  const point = headingPoint(center, angle, 0.65);
  return (
    <>
      <TranslationGuide center={center} />
      <RotationGuide center={center} angle={angle} point={point} />
      {position(props, center)}
      {heading(props, center, point)}
    </>
  );
}

/**
 * Renders the position and heading controls for a pose.
 * @param props - Analyzed geometry and handle renderers.
 * @returns The position and heading overlay elements.
 */
function PoseHandles(props: ShapeProps) {
  const center = { x: props.value("x"), y: props.value("y") };
  const point = headingPoint(center, props.value("heading"), 0.65);
  return (
    <>
      {position(props, center)}
      {heading(props, center, point)}
    </>
  );
}

/**
 * Renders center, heading, and size or radius controls for a shape.
 * @param options - Shape renderers, center, half-sizes, and radius mode.
 * @returns The shape's interactive control elements.
 */
function ShapeControls({
  props,
  center,
  angle = props.value("center.heading"),
  halfX,
  halfY,
  radius
}: {
  props: ShapeProps;
  center: Point;
  angle?: number;
  halfX: number;
  halfY: number;
  radius: boolean;
}) {
  const cosine = Math.cos(angle);
  const sine = Math.sin(angle);
  /**
   * Converts shape-local coordinates into the geometry frame.
   * @param x - Shape-local x coordinate.
   * @param y - Shape-local y coordinate.
   * @returns The rotated and translated geometry-frame point.
   */
  const point = (x: number, y: number) => ({
    x: center.x + x * cosine - y * sine,
    y: center.y + x * sine + y * cosine
  });
  const sizeId = radius ? "radius" : "size.x";
  const sizeLabel = radius ? "Geometry radius" : "Geometry x size";
  return (
    <>
      {position(props, center, "center.")}
      {heading(props, center, point(Math.max(halfX, 0.35) + 0.3, 0), "center.")}
      {props.handle(
        sizeLabel,
        point(Math.max(halfX, 0.2), 0),
        props.canEdit(sizeId) ? "x" : "locked",
        sizeId,
        "center.",
        center
      )}
      {!radius &&
        props.handle(
          "Geometry y size",
          point(0, Math.max(halfY, 0.2)),
          props.canEdit("size.y") ? "y" : "locked",
          "size.y",
          "center.",
          center
        )}
    </>
  );
}

/**
 * Applies the center and heading transform to a shape outline.
 * @param props - Geometry-frame center, angle in radians, and outline children.
 * @returns An SVG group in the shape's local frame.
 */
function ShapeFrame({
  center,
  angle,
  children
}: {
  center: Point;
  angle: number;
  children: ReactNode;
}) {
  return (
    <g
      transform={`translate(${center.x} ${center.y}) rotate(${(angle * 180) / Math.PI})`}
    >
      {children}
    </g>
  );
}

/**
 * Draws a centered rectangle from its half-width and half-height.
 * @param props - Rectangle half-width and half-height.
 * @returns An SVG rectangle centered at the local origin.
 */
function RectangleOutline({ halfX, halfY }: { halfX: number; halfY: number }) {
  return (
    <rect
      x={-halfX}
      y={-halfY}
      width={2 * halfX}
      height={2 * halfY}
      fill="#f3d54e33"
      stroke="#f3d54e"
      strokeWidth={0.04}
      pointerEvents="none"
    />
  );
}

/**
 * Draws a centered ellipse from its two semi-axis lengths.
 * @param props - Horizontal and vertical semi-axis lengths.
 * @returns An SVG ellipse centered at the local origin.
 */
function EllipseOutline({ halfX, halfY }: { halfX: number; halfY: number }) {
  return (
    <ellipse
      rx={halfX}
      ry={halfY}
      fill="#f3d54e33"
      stroke="#f3d54e"
      strokeWidth={0.04}
      pointerEvents="none"
    />
  );
}

/**
 * Renders rectangle controls for a corner-pose and opposite-corner
 * representation, whose first corner heading aligns the local x axis.
 * @param props - Analyzed rectangle and handle renderers.
 * @returns The rectangle outline and interactive controls.
 */
function RectangleCornerHandles(props: ShapeProps) {
  const first = { x: props.value("corner.0.x"), y: props.value("corner.0.y") };
  const opposite = {
    x: props.value("corner.1.x"),
    y: props.value("corner.1.y")
  };
  const angle = props.value("corner.0.heading");
  const center = {
    x: (first.x + opposite.x) / 2,
    y: (first.y + opposite.y) / 2
  };
  const dx = opposite.x - first.x;
  const dy = opposite.y - first.y;
  const halfX = Math.abs(dx * Math.cos(angle) + dy * Math.sin(angle)) / 2;
  const halfY = Math.abs(-dx * Math.sin(angle) + dy * Math.cos(angle)) / 2;
  const headingHandle = headingPoint(first, angle, 0.65);
  return (
    <>
      <ShapeFrame center={center} angle={angle}>
        <RectangleOutline halfX={halfX} halfY={halfY} />
      </ShapeFrame>
      <RotationGuide center={first} angle={angle} point={headingHandle} />
      {props.handle(
        "Corner 1",
        first,
        props.positionFreedom("corner.0."),
        "position",
        "corner.0.",
        first
      )}
      {props.handle(
        "Corner 1 heading",
        headingHandle,
        props.canEdit("corner.0.heading") ? "rotation" : "locked",
        "rectangle-heading",
        "corner.0.",
        first
      )}
      {props.handle(
        "Corner 2",
        opposite,
        props.positionFreedom("corner.1."),
        "position",
        "corner.1.",
        opposite
      )}
      <ShapeControls
        props={props}
        center={center}
        angle={angle}
        halfX={halfX}
        halfY={halfY}
        radius={false}
      />
    </>
  );
}

/**
 * Renders rectangle controls for a center-and-size representation.
 * @param props - Analyzed rectangle and handle renderers.
 * @returns The rectangle outline and interactive controls.
 */
function RectanglePoseSizeHandles(props: ShapeProps) {
  const center = { x: props.value("center.x"), y: props.value("center.y") };
  const halfX = props.value("size.x") / 2;
  const halfY = props.value("size.y") / 2;
  return (
    <>
      <ShapeFrame center={center} angle={props.value("center.heading")}>
        <RectangleOutline halfX={halfX} halfY={halfY} />
      </ShapeFrame>
      <ShapeControls
        props={props}
        center={center}
        halfX={halfX}
        halfY={halfY}
        radius={false}
      />
    </>
  );
}

/**
 * Renders ellipse controls for a center-and-semi-axes representation.
 * @param props - Analyzed ellipse and handle renderers.
 * @returns The ellipse outline and interactive controls.
 */
function EllipsePoseSizeHandles(props: ShapeProps) {
  const center = { x: props.value("center.x"), y: props.value("center.y") };
  const halfX = props.value("size.x");
  const halfY = props.value("size.y");
  return (
    <>
      <ShapeFrame center={center} angle={props.value("center.heading")}>
        <EllipseOutline halfX={halfX} halfY={halfY} />
      </ShapeFrame>
      <ShapeControls
        props={props}
        center={center}
        halfX={halfX}
        halfY={halfY}
        radius={false}
      />
    </>
  );
}

/**
 * Renders a circle outline and its center, heading, and radius controls.
 * @param props - Analyzed circle and handle renderers.
 * @returns The circle outline and interactive controls.
 */
function CircleHandles(props: ShapeProps) {
  const center = { x: props.value("center.x"), y: props.value("center.y") };
  const radius = props.value("radius");
  return (
    <>
      <ShapeFrame center={center} angle={props.value("center.heading")}>
        <EllipseOutline halfX={radius} halfY={radius} />
      </ShapeFrame>
      <ShapeControls
        props={props}
        center={center}
        halfX={radius}
        halfY={radius}
        radius
      />
    </>
  );
}

/**
 * Renders a regular polygon from its editable circle and center pose.
 * @param props - Analyzed regular polygon and handle renderers.
 * @returns The polygon outline and interactive controls.
 */
function RegularPolygonHandles(props: ShapeProps) {
  const center = { x: props.value("center.x"), y: props.value("center.y") };
  const radius = props.value("radius");
  const count = props.value("vertexCount");
  const inscribedCircle =
    props.geometry.representation === "regular-polygon-inscribed-circle";
  const halfAngle = Math.PI / count;
  const circumradius = inscribedCircle ? radius / Math.cos(halfAngle) : radius;
  const points = Array.from({ length: count }, (_, index) => {
    const angle =
      (inscribedCircle ? halfAngle : 0) + (2 * Math.PI * index) / count;
    return `${circumradius * Math.cos(angle)},${circumradius * Math.sin(angle)}`;
  });
  return (
    <>
      <ShapeFrame center={center} angle={props.value("center.heading")}>
        <polygon
          data-regular-polygon-outline
          points={points.join(" ")}
          fill="#f3d54e"
          fillOpacity={0.25}
          stroke="#f3d54e"
          strokeWidth={2}
          vectorEffect="non-scaling-stroke"
          pointerEvents="none"
        />
        <circle
          data-regular-polygon-circle={
            inscribedCircle ? "inscribed" : "circumscribed"
          }
          r={radius}
          fill="none"
          stroke="#f3d54e"
          strokeWidth={1}
          strokeDasharray="4 3"
          vectorEffect="non-scaling-stroke"
          pointerEvents="none"
        />
        <line
          data-regular-polygon-radius
          x1={0}
          y1={0}
          x2={radius}
          y2={0}
          stroke="#f3d54e"
          strokeWidth={1}
          strokeDasharray="4 3"
          vectorEffect="non-scaling-stroke"
          pointerEvents="none"
        />
      </ShapeFrame>
      <ShapeControls
        props={props}
        center={center}
        halfX={radius}
        halfY={radius}
        radius
      />
    </>
  );
}

/**
 * Renders polygon vertices, whole-shape controls, and available edit actions.
 * @param props - Analyzed polygon and handle/action renderers.
 * @returns The polygon outline and interactive controls.
 */
function PolygonHandles(props: ShapeProps) {
  const { onInsertVertex, onRemoveVertex } = props;
  const vertices = vertexPrefixes(props.geometry.components);
  const points = vertices.map((id) => ({
    x: props.value(id + "x"),
    y: props.value(id + "y")
  }));
  const center = points.reduce(
    (sum, p) => ({
      x: sum.x + p.x / points.length,
      y: sum.y + p.y / points.length
    }),
    { x: 0, y: 0 }
  );
  const x =
    vertices.length > 0 && vertices.every((id) => props.canEdit(id + "x"));
  const y =
    vertices.length > 0 && vertices.every((id) => props.canEdit(id + "y"));
  const radius = points.reduce(
    (max, p) => Math.max(max, Math.hypot(p.x - center.x, p.y - center.y)),
    0.35
  );
  const firstPoint = points.find((p) => p.x !== center.x || p.y !== center.y);
  const angle = firstPoint
    ? Math.atan2(firstPoint.y - center.y, firstPoint.x - center.x)
    : 0;
  const rotationPoint = headingPoint(center, angle, radius + 0.5);
  return (
    <>
      {vertices.length > 0 && (
        <polygon
          points={points.map((p) => `${p.x},${p.y}`).join(" ")}
          fill="#f3d54e33"
          stroke="#f3d54e"
          strokeWidth={0.04}
          pointerEvents="none"
        />
      )}
      {props.geometry.canInsertVertex &&
        onInsertVertex &&
        points.map((start, index) => {
          const end = points[(index + 1) % points.length];
          return props.polygonAction(
            "edge",
            index,
            start.x / 2 + end.x / 2,
            start.y / 2 + end.y / 2,
            onInsertVertex
          );
        })}
      {props.geometry.canInsertVertex &&
        vertices.length > 3 &&
        onRemoveVertex &&
        points.map((vertex, index) =>
          props.polygonAction(
            "remove",
            index,
            vertex.x + 0.22,
            vertex.y + 0.22,
            onRemoveVertex
          )
        )}
      {vertices.map((id, index) =>
        props.handle(
          `Vertex ${index + 1}`,
          points[index],
          props.positionFreedom(id),
          "position",
          id,
          points[index]
        )
      )}
      {vertices.length > 1 && (
        <>
          {props.handle(
            "Polygon position",
            center,
            axisFreedom(x, y),
            "polygon-position",
            "",
            center
          )}
          {props.handle(
            "Polygon rotation",
            rotationPoint,
            x && y ? "rotation" : "locked",
            "polygon-heading",
            "",
            center
          )}
        </>
      )}
    </>
  );
}

/**
 * Selects the overlay matching the analyzed geometry type and representation.
 * @param props - Analyzed geometry and shape rendering callbacks.
 * @returns The matching shape overlay.
 * @throws If the geometry type is unsupported.
 */
export default function GeometryHandleShape(props: ShapeProps) {
  switch (props.geometry.type) {
    case "Translation":
      return <TranslationHandles {...props} />;
    case "Rotation":
      return <RotationHandles {...props} />;
    case "Transform":
      return <TransformHandles {...props} />;
    case "Pose":
      return <PoseHandles {...props} />;
    case "Rectangle":
      return props.geometry.representation === "rectangle-corners" ? (
        <RectangleCornerHandles {...props} />
      ) : (
        <RectanglePoseSizeHandles {...props} />
      );
    case "Ellipse":
      return props.geometry.representation === "circle" ? (
        <CircleHandles {...props} />
      ) : (
        <EllipsePoseSizeHandles {...props} />
      );
    case "Polygon":
      if (props.geometry.representation === "polygon-rectangle") {
        return <RectanglePoseSizeHandles {...props} />;
      }
      if (props.geometry.representation === "rectangle-corners") {
        return <RectangleCornerHandles {...props} />;
      }
      return props.geometry.representation ===
        "regular-polygon-inscribed-circle" ||
        props.geometry.representation ===
          "regular-polygon-circumscribed-circle" ? (
        <RegularPolygonHandles {...props} />
      ) : (
        <PolygonHandles {...props} />
      );
    default:
      throw new Error(`Unsupported geometry type: ${props.geometry.type}`);
  }
}
