import { observer } from "mobx-react";
import type { RefObject } from "react";
import { doc } from "../../../document/DocumentManager";
import { sample } from "../../../util/MathUtil";
import RobotPreview from "./RobotPreview";

export default observer(function InterpolatedRobot({
  timestamp,
  frame,
  scale
}: {
  timestamp: number;
  frame: RefObject<SVGGElement | null>;
  scale: number;
}) {
  const path = doc.pathlist.activePath;
  const trajectory = path.trajectory.fullTrajectory;
  if (trajectory.length < 2 || !path.generatedConfig) return null;
  const pose = sample(timestamp, trajectory);
  if (!pose) return null;
  return (
    <RobotPreview
      pose={pose}
      config={path.generatedConfig}
      frame={frame}
      scale={scale}
    />
  );
});
