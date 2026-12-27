import { doc, uiState } from "../../../document/DocumentManager";

import { observer } from "mobx-react";
import {
  PathGradientArgs,
  PathGradients
} from "../../config/robotconfig/PathGradient";
import { useEvaluatedRobotConfig } from "../../config/robotconfig/RobotConfigSummary";

function FieldGeneratedLines() {
  const { config } = useEvaluatedRobotConfig();
  const path = doc.pathlist.activePath;
  let generatedPathString = "";
  const trajectory = path.ui.generating
    ? path.ui.generationProgress
    : path.trajectory.fullTrajectory;
  // preserve the access of generationIterationNumber
  // to trigger rerenders when mutating the in-progress trajectory in place
  const _ = path.ui.generationIterationNumber;
  trajectory.forEach((sample) => {
    generatedPathString += `${sample.pose.translation.x},${sample.pose.translation.y} `;
  });
  const key = uiState.selectedPathGradient as keyof typeof PathGradients;
  const pathGradient = PathGradients[key];
  const floorSpeed = config
    ? (config.motor.freeSpeed / config.gearing) * config.radius
    : Number.NaN;
  if (
    pathGradient === undefined ||
    uiState.selectedPathGradient == PathGradients.None.name ||
    (key === "LinearVelocity" &&
      (!Number.isFinite(floorSpeed) || floorSpeed <= 0))
  ) {
    return (
      <polyline
        points={generatedPathString}
        stroke="var(--select-yellow)"
        strokeWidth={0.05}
        fill="transparent"
        style={{ pointerEvents: "none" }}
      ></polyline>
    );
  }
  return (
    <>
      <g>
        {trajectory.length > 1 &&
          trajectory.map((sample, i, samples) => {
            if (i == samples.length - 1) {
              return undefined;
            }
            const nextSample = samples[i + 1];

            const args: PathGradientArgs = {
              samples: path.ui.generating
                ? path.ui.generationProgress
                : path.trajectory.samples,
              index: i,
              section: path.ui.generating
                ? 0
                : (path.trajectory.getIdxOfFullTrajectory(i) ?? [0, 0])[0],
              floorSpeed
            };
            // 0 t = red, 1 t = green
            return (
              <line
                key={i}
                x1={sample.pose.translation.x}
                y1={sample.pose.translation.y}
                x2={nextSample.pose.translation.x}
                y2={nextSample.pose.translation.y}
                strokeWidth={0.05}
                stroke={pathGradient.function(args)}
              ></line>
            );
          })}
      </g>
    </>
  );
}
export default observer(FieldGeneratedLines);
