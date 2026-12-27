import { observer } from "mobx-react";
import { IConstraintStore } from "../../../../document/ConstraintStore";
import { doc } from "../../../../document/DocumentManager";
import FieldConstraintRangeLayer from "./FieldConstraintRangeLayer";
import PointAtOverlay from "./PointAtOverlay";
import { IHolonomicWaypointStore } from "../../../../document/HolonomicWaypointStore";

type Props = {
  constraint?: IConstraintStore;
  points: IHolonomicWaypointStore[];
  lineColor: string;
};
function FieldConstraintDisplayLayer(props: Props) {
  const constraint = props.constraint;
  if (constraint === undefined) {
    return <></>;
  }
  const startIndex = constraint.getStartWaypointIndex(props.points);
  const endIndex = constraint.getEndWaypointIndex(props.points);
  if (startIndex === undefined) {
    return <></>;
  }
  return (
    <g>
      <FieldConstraintRangeLayer
        points={doc.pathlist.activePath.params.waypoints}
        start={startIndex}
        end={endIndex}
        lineColor={props.lineColor}
        id="display"
      ></FieldConstraintRangeLayer>
      {constraint.selected &&
        (constraint.data.type === "PointAt" ||
          constraint.data.type === "Heading") && (
          <PointAtOverlay
            data={constraint.data}
            start={constraint.getStartWaypoint(props.points)}
          />
        )}
    </g>
  );
}
export default observer(FieldConstraintDisplayLayer);
