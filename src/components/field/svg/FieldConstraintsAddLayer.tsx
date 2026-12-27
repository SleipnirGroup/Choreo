import { Fragment } from "react";
import { doc, uiState } from "../../../document/DocumentManager";

import { observer } from "mobx-react";
import { ViewLayers } from "../../../document/UIData";

function FieldConstraintsAddLayer() {
  const layers = uiState.layers;
  const activePath = doc.pathlist.activePath;
  const selectedConstraint = uiState.getSelectedConstraintKey();
  const selectedConstraintDefinition =
    uiState.getSelectedConstraintDefinition();
  const waypoints = activePath.params.waypoints;
  return (
    <>
      {/* Draw circles on each waypoint */}
      {selectedConstraintDefinition!.wptScope &&
        waypoints.map((point, index) => {
          const activePath = doc.pathlist.activePath;
          const position = point.pose.val?.translation;
          if (!position) return null;
          if (
            (activePath.ui.visibleWaypointsStart <= index &&
              activePath.ui.visibleWaypointsEnd >= index) ||
            !layers[ViewLayers.Focus]
          ) {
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
                  doc.history.startGroup(() => {
                    const constraintToAdd = selectedConstraint;
                    const newConstraint = activePath.params.addConstraint(
                      constraintToAdd,
                      true,
                      { uuid: point.uuid }
                    );

                    if (newConstraint !== undefined) {
                      if (newConstraint.wptScope) {
                        if (newConstraint.sgmtScope) {
                          newConstraint.setTo({ uuid: point.uuid });
                        }
                      }
                      doc.setSelectedSidebarItem(newConstraint);
                    }
                    doc.history.stopGroup();
                  });
                }}
              ></circle>
            );
          }
        })}
      {selectedConstraintDefinition!.sgmtScope &&
        activePath.params.waypoints.slice(0, -1).map((point1, index) => {
          const point2 = activePath.params.waypoints[index + 1];
          const first = point1.pose.val?.translation;
          const second = point2.pose.val?.translation;
          if (!first || !second) return null;
          if (
            (activePath.ui.visibleWaypointsStart <= index &&
              activePath.ui.visibleWaypointsEnd >= index + 1) ||
            !layers[ViewLayers.Focus]
          ) {
            return (
              <Fragment key={`frag-${index}-${index + 1}`}>
                <line
                  key={`line-${index}-${index + 1}`}
                  x1={first.x}
                  x2={second.x}
                  y1={first.y}
                  y2={second.y}
                  strokeDasharray={0.2}
                  stroke="white"
                  strokeWidth={0.05}
                ></line>
                <circle
                  key={`${index}-${index + 1}`}
                  cx={(first.x + second.x) / 2}
                  cy={(first.y + second.y) / 2}
                  r={0.2}
                  fill={"black"}
                  fillOpacity={0.2}
                  stroke="white"
                  strokeWidth={0.05}
                  onClick={() => {
                    doc.history.startGroup(() => {
                      const constraintToAdd =
                        uiState.getSelectedConstraintKey();

                      const newConstraint = activePath.params.addConstraint(
                        constraintToAdd,
                        true,
                        { uuid: point1.uuid },
                        { uuid: point2.uuid }
                      );

                      if (newConstraint !== undefined) {
                        doc.setSelectedSidebarItem(newConstraint);
                      }
                    });
                    doc.history.stopGroup();
                  }}
                ></circle>
              </Fragment>
            );
          }
        })}
    </>
  );
}

export default observer(FieldConstraintsAddLayer);
