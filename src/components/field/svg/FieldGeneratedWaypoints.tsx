import { Component } from "react";
import { doc } from "../../../document/DocumentManager";

import { observer } from "mobx-react";

type Props = object;

type State = object;

class FieldSamples extends Component<Props, State> {
  state = {};

  render() {
    const path = doc.pathlist.activePath;
    const snapshot = path.snapshot;
    if (!snapshot) return null;
    return (
      <>
        {snapshot.waypoints.map((point, idx) => {
          const pose = point.pose.val;
          if (!pose) return null;
          let color = "white";
          if (idx === 0) {
            color = "green";
          } else if (idx === snapshot.waypoints.length - 1) {
            color = "red";
          }
          if (point.fixHeading) {
            return (
              <g
                key={idx}
                transform={` translate(${pose.translation.x}, ${pose.translation.y}) rotate(${
                  (pose.rotation.radians * 180) / Math.PI
                })`}
              >
                <circle cx={0} cy={0} r={0.04} fill={color}></circle>
                <circle cx={0.1} cy={0} r={0.04} fill={color}></circle>
                <rect
                  x={-0.1}
                  y={-0.1}
                  width={0.2}
                  height={0.2}
                  stroke={color}
                  strokeWidth={0.04}
                  fill="none"
                ></rect>
              </g> // Full
            );
          } else if (point.fixTranslation) {
            return (
              <circle cx={pose.translation.x} cy={pose.translation.y} r={0.08} fill={color}></circle>
            );
            // Translation
          } else {
            return <></>;
            // Empty
          }
        })}
      </>
    );
  }
}
export default observer(FieldSamples);
