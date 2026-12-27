import { Component } from "react";
import { doc } from "../../../document/DocumentManager";

import { observer } from "mobx-react";

type Props = object;

type State = object;

class FieldConstraintsAddLayer extends Component<Props, State> {
  state = {};

  render() {
    const activePath = doc.pathlist.activePath;
    const waypoints = activePath.params.waypoints;
    return (
      <>
        {/* Draw circles on each waypoint */}
        {waypoints.map((point, index) => {
          const position = point.pose.val?.translation;
          if (!position) return null;
          return (
            <circle
              key={index}
              cx={position.x}
              cy={position.y}
              r={0.2}
              fill={"black"}
              fillOpacity={0.2}
              stroke="white"
              strokeWidth={0.05}
              onClick={() => {
                const newMarker = activePath.addEventMarker();

                newMarker.from.setTarget({ uuid: point.uuid });
                doc.setSelectedSidebarItem(newMarker);
              }}
            ></circle>
          );
        })}
      </>
    );
  }
}
export default observer(FieldConstraintsAddLayer);
