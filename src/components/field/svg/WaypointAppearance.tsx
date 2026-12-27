import type { RobotConfig, Waypoint } from "@choreo/document";

type Props = {
  waypoint: Waypoint;
  pose: NonNullable<Waypoint["pose"]["val"]>;
  index: number;
  count: number;
  selected: boolean;
  hovered?: boolean;
  bumpers?: RobotConfig["bumpers"]["vertices"];
};

export function waypointDimensions(bumpers: Props["bumpers"]) {
  if (!bumpers?.length) return { front: 0.45, size: 0.9 };
  const xs = bumpers.map((vertex) => vertex.x);
  const ys = bumpers.map((vertex) => vertex.y);
  const size = Math.min(
    Math.max(...xs) - Math.min(...xs),
    Math.max(...ys) - Math.min(...ys)
  );
  return { front: Math.max(...xs), size: size > 0 ? size : 0.9 };
}

export default function WaypointAppearance({
  waypoint,
  pose,
  index,
  count,
  selected,
  hovered,
  bumpers
}: Props) {
  const { front, size } = waypointDimensions(bumpers);
  const color = selected
    ? "var(--select-yellow)"
    : hovered
      ? "white"
      : count > 1 && index === 0
        ? "green"
        : count > 1 && index === count - 1
          ? "red"
          : "var(--accent-purple)";
  const outline = selected
    ? "var(--select-yellow)"
    : hovered
      ? "white"
      : "var(--accent-purple)";
  const triangleSide = 0.2 * Math.sqrt((Math.PI * Math.sqrt(3)) / 3) * size;
  const triangleHeight = (Math.sqrt(3) / 2) * triangleSide;
  return (
    <g
      data-waypoint-appearance
      data-waypoint-id={waypoint.uuid}
      data-waypoint-mode={
        waypoint.fixTranslation
          ? waypoint.fixHeading
            ? "pose"
            : "translation"
          : waypoint.fixHeading
            ? "heading"
            : "empty"
      }
      transform={`translate(${pose.translation.x} ${pose.translation.y}) rotate(${(pose.rotation.radians * 180) / Math.PI})`}
      pointerEvents="none"
      aria-hidden="true"
    >
      {waypoint.fixTranslation && waypoint.fixHeading && bumpers && (
        <polygon
          data-waypoint-bumpers
          points={bumpers.map(({ x, y }) => `${x},${y}`).join(" ")}
          fill="none"
          stroke={outline}
          strokeWidth={0.05}
        />
      )}
      {waypoint.fixHeading && (
        <polygon
          data-waypoint-heading
          transform={`translate(${front} 0)`}
          points={`${-triangleHeight / 2},${triangleSide / 2} ${-triangleHeight / 2},${-triangleSide / 2} ${triangleHeight / 2},0`}
          fill={outline}
          stroke="black"
          strokeWidth={0.03}
        />
      )}
      <circle
        data-waypoint-center
        r={0.15 * size}
        fill={waypoint.fixTranslation ? color : "transparent"}
        stroke={waypoint.fixTranslation ? "black" : color}
        strokeWidth={0.03}
      />
    </g>
  );
}
