import { Component } from "react";
import { doc } from "../../../document/DocumentManager";

import { observer } from "mobx-react";

type Props = object;

type State = object;

class FieldPathLines extends Component<Props, State> {
  state = {};

  render() {
    let pathString = "";
    let connected = false;
    doc.pathlist.activePath.params.waypoints.forEach((point, _index) => {
      const position = point.pose.val?.translation;
      if (!position) {
        connected = false;
        return;
      }
      pathString += `${connected ? "L" : "M"} ${position.x} ${position.y} `;
      connected = true;
    });
    return (
      <>
        <path
          d={pathString}
          stroke="grey"
          strokeWidth={0.05}
          fill="transparent"
          style={{ pointerEvents: "none" }}
        ></path>
      </>
    );
  }
}
export default observer(FieldPathLines);
