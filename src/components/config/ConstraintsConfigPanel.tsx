import { observer } from "mobx-react";
import { Component } from "react";
import { IConstraintStore } from "../../document/ConstraintStore";
import { IHolonomicWaypointStore } from "../../document/HolonomicWaypointStore";
import ExpressionField from "../input/ExpressionField";
import ExpressionInputList from "../input/ExpressionInputList";
import ScopeSlider from "./ScopeSlider";
import styles from "./WaypointConfigPanel.module.css";

type Props = {
  constraint: IConstraintStore;
  points: IHolonomicWaypointStore[];
};

type State = object;

class ConstraintsConfigPanel extends Component<Props, State> {
  state = {};
  render() {
    const constraint = this.props.constraint;
    const definition = constraint.data.def;
    const isSegmentConstraint = definition.sgmtScope;
    const points = this.props.points;
    let startIndex =
      (this.props.constraint.getStartWaypointIndex(points) ?? 0) + 1;
    let endIndex = (this.props.constraint.getEndWaypointIndex(points) ?? 0) + 1;

    const pointcount = points.length;
    if (this.props.constraint.from === "first") {
      startIndex = 0;
    }
    if (this.props.constraint.from === "last") {
      startIndex = pointcount + 1;
    }
    if (this.props.constraint.to === "last") {
      endIndex = pointcount + 1;
    }
    if (this.props.constraint.to === "first") {
      endIndex = 0;
    }

    return (
      <div
        className={styles.WaypointPanel}
        style={{
          width: `min(80%, max(300px, calc(${pointcount} * 3ch + 8ch)))`
        }}
      >
        <ScopeSlider
          isRange={isSegmentConstraint}
          startIndex={startIndex}
          endIndex={endIndex}
          sliderProps={{
            getAriaLabel: (index) =>
              index === 0 ? "Constraint scope start" : "Constraint scope end"
          }}
          setRange={(selection) => {
            const lastIdx = pointcount + 1;

            const scope = selection.map((idx) => {
              if (idx == 0) {
                return "first";
              } else if (idx == lastIdx) {
                return "last";
              } else {
                return { uuid: points[idx - 1]?.uuid ?? "" };
              }
            });
            this.props.constraint.setFrom(scope[0]);
            this.props.constraint.setTo(scope[1]);
          }}
          points={points}
        ></ScopeSlider>

        <ExpressionInputList>
          {Object.entries(definition.properties).map((entry) => {
            const [key, propdef] = entry;
            const expression = constraint.data.getProperty(key);
            return (
              <ExpressionField
                key={key}
                label={propdef.name}
                description={propdef.description}
                source={expression.exp}
                expectedType={
                  propdef.kind === "translation"
                    ? "Translation"
                    : propdef.kind === "rotation"
                      ? "Rotation"
                      : undefined
                }
                onDraftChange={
                  "setDraft" in expression
                    ? (source) => expression.setDraft(source)
                    : undefined
                }
                onCommit={(source) => expression.setSource(source)}
              />
            );
          })}
        </ExpressionInputList>
      </div>
    );
  }
}
export default observer(ConstraintsConfigPanel);
