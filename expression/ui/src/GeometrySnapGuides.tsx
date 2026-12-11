import { useId } from "react";
import type { Drag } from "./geometryDrag";
import type { Freedom } from "./GeometryHandleShapes";

type Point = Drag["start"];

function RotationSnapGuide({
  center,
  radius
}: {
  center: Point;
  radius: number;
}) {
  return (
    <g
      data-geometry-guide="rotation-snap"
      stroke="var(--select-yellow, #f3d54e)"
      strokeOpacity={0.7}
      strokeWidth={1}
      pointerEvents="none"
      aria-hidden="true"
    >
      {Array.from({ length: 72 }, (_, index) => {
        const angle = (index * Math.PI) / 36;
        const inner = Math.max(0, radius - (index % 3 === 0 ? 0.16 : 0.08));
        const outer = radius + 0.08;
        return (
          <line
            key={index}
            x1={center.x + inner * Math.cos(angle)}
            y1={center.y + inner * Math.sin(angle)}
            x2={center.x + outer * Math.cos(angle)}
            y2={center.y + outer * Math.sin(angle)}
            vectorEffect="non-scaling-stroke"
          />
        );
      })}
    </g>
  );
}

function TranslationSnapGuide({ center }: { center: Point }) {
  const id = useId();
  return (
    <g
      data-geometry-guide="translation-snap"
      strokeWidth={1}
      pointerEvents="none"
      aria-hidden="true"
    >
      <defs>
        {(["x", "y"] as const).map((axis) => (
          <linearGradient
            key={axis}
            id={`${id}-${axis}`}
            gradientUnits="userSpaceOnUse"
            x1={center.x - (axis === "x" ? 2 : 0)}
            y1={center.y - (axis === "y" ? 2 : 0)}
            x2={center.x + (axis === "x" ? 2 : 0)}
            y2={center.y + (axis === "y" ? 2 : 0)}
          >
            <stop
              offset="0%"
              stopColor="var(--select-yellow, #f3d54e)"
              stopOpacity={0}
            />
            <stop
              offset="50%"
              stopColor="var(--select-yellow, #f3d54e)"
              stopOpacity={0.7}
            />
            <stop
              offset="100%"
              stopColor="var(--select-yellow, #f3d54e)"
              stopOpacity={0}
            />
          </linearGradient>
        ))}
      </defs>
      <line
        x1={center.x - 2}
        y1={center.y}
        x2={center.x + 2}
        y2={center.y}
        stroke={`url(#${id}-x)`}
        vectorEffect="non-scaling-stroke"
      />
      <line
        x1={center.x}
        y1={center.y - 2}
        x2={center.x}
        y2={center.y + 2}
        stroke={`url(#${id}-y)`}
        vectorEffect="non-scaling-stroke"
      />
    </g>
  );
}

/**
 * Renders the snap guide corresponding to a handle's movement.
 * @param props - Handle movement and guide anchor.
 * @returns The applicable guide, or null when snapping is unavailable.
 */
export function GeometrySnapGuide({
  freedom,
  mode,
  location,
  origin
}: {
  freedom: Freedom;
  mode: Drag["mode"];
  location: Point;
  origin: Point;
}) {
  if (freedom === "rotation") {
    return (
      <RotationSnapGuide
        center={origin}
        radius={Math.hypot(location.x - origin.x, location.y - origin.y)}
      />
    );
  }
  if (
    freedom === "xy" &&
    (mode === "position" || mode === "polygon-position")
  ) {
    return <TranslationSnapGuide center={location} />;
  }
  return null;
}
