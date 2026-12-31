import { observer } from "mobx-react";
import { Component } from "react";
import { doc } from "../../../document/DocumentManager";
import ExpressionInput from "../../input/ExpressionInput";
import ExpressionInputList from "../../input/ExpressionInputList";

type Props = { rowGap: number };

type State = object;

class MecanumConfigPanel extends Component<Props, State> {
  render() {
    const config = doc.robotConfig;
    return (
      <ExpressionInputList rowGap={this.props.rowGap}>
        <ExpressionInput
          title="Front Wheel X"
          enabled={true}
          roundingPrecision={3}
          number={config.frontLeft.x}
          maxWidthCharacters={8}
          titleTooltip="X coordinate of front wheels"
        />

        <ExpressionInput
          title="Front Left Y"
          enabled={true}
          roundingPrecision={3}
          number={config.frontLeft.y}
          maxWidthCharacters={8}
          titleTooltip="Y coordinate of front left wheel"
        />
        <ExpressionInput
          title="Back Wheel X"
          enabled={true}
          roundingPrecision={3}
          number={config.backLeft.x}
          maxWidthCharacters={8}
          titleTooltip="X coordinate of back wheels (negative)"
        />

        <ExpressionInput
          title="Back Left Y"
          enabled={true}
          roundingPrecision={3}
          number={config.backLeft.y}
          maxWidthCharacters={8}
          titleTooltip="Y coordinate of back left wheel"
        />

        <ExpressionInput
          title="Strafe Eff."
          enabled={true}
          roundingPrecision={2}
          number={config.strafeEfficiency}
          maxWidthCharacters={8}
          titleTooltip="Fraction of wheel force the rollers transmit sideways (0 to 1). Measure as strafe acceleration divided by forward acceleration."
        />
      </ExpressionInputList>
    );
  }
}
export default observer(MecanumConfigPanel);
