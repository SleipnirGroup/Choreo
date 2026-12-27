import { useLayoutEffect, useState, type RefObject } from "react";
import type { RobotConfig } from "@choreo/document";
import type { Pose } from "../../../util/MathUtil";
import { waypointDimensions } from "./WaypointAppearance";

type Props = {
  pose: Pose;
  config: RobotConfig;
  frame: RefObject<SVGGElement | null>;
  scale: number;
};

function wheelPositions(config: RobotConfig) {
  if (config.driveType === "Swerve") {
    return config.swerve.positions.vertices;
  }
  if (config.driveType === "Differential") {
    const halfTrackwidth = config.differential.trackwidth / 2;
    return [
      { x: 0, y: halfTrackwidth },
      { x: 0, y: -halfTrackwidth }
    ];
  }
  const { center, xWidth, yWidth } = config.mecanum.positions;
  const cos = Math.cos(center.rotation.radians);
  const sin = Math.sin(center.rotation.radians);
  return [
    [xWidth / 2, yWidth / 2],
    [xWidth / 2, -yWidth / 2],
    [-xWidth / 2, -yWidth / 2],
    [-xWidth / 2, yWidth / 2]
  ].map(([x, y]) => ({
    x: center.translation.x + x * cos - y * sin,
    y: center.translation.y + x * sin + y * cos
  }));
}

export default function RobotPreview({ pose, config, frame, scale }: Props) {
  const [fieldScalingFactor, setFieldScalingFactor] = useState(0);
  useLayoutEffect(() => {
    const svg = frame.current?.ownerSVGElement;
    if (!svg) return;
    const update = () => {
      const matrix = frame.current?.getScreenCTM();
      if (matrix) {
        const pixelsPerMeter = Math.hypot(matrix.c, matrix.d);
        if (pixelsPerMeter > 0) setFieldScalingFactor(1 / pixelsPerMeter);
      }
    };
    update();
    const observer = new ResizeObserver(update);
    observer.observe(svg);
    return () => observer.disconnect();
  }, [frame, scale]);
  const { front, size } = waypointDimensions(config.bumpers.vertices);
  const side = 0.2 * Math.sqrt((Math.PI * Math.sqrt(3)) / 3) * size;
  const height = (Math.sqrt(3) / 2) * side;
  return (
    <g
      id="robot-preview"
      transform={`translate(${pose.x} ${pose.y}) rotate(${(pose.rot * 180) / Math.PI})`}
      pointerEvents="none"
    >
      <defs>
        <polygon
          id="robot-preview-bumpers"
          points={config.bumpers.vertices
            .map(({ x, y }) => `${x},${y}`)
            .join(" ")}
        />
        <clipPath id="robot-preview-clip">
          <use href="#robot-preview-bumpers" />
        </clipPath>
      </defs>
      <use
        href="#robot-preview-bumpers"
        clipPath="url(#robot-preview-clip)"
        stroke="white"
        strokeWidth={5 * fieldScalingFactor}
        fill="transparent"
        vectorEffect="non-scaling-stroke"
      />
      <polygon
        transform={`translate(${front} 0)`}
        fill="white"
        points={`${-height / 2},${side / 2} ${-height / 2},${-side / 2} ${height / 2},0`}
      />
      {wheelPositions(config).map(({ x, y }, index) => (
        <circle key={index} cx={x} cy={y} r={config.radius} fill="white" />
      ))}
    </g>
  );
}
