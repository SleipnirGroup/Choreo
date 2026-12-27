import { Checkbox, FormControlLabel, TextField, Tooltip } from "@mui/material";
import { observer } from "mobx-react";
import { Component, useEffect, useState } from "react";
import { toast } from "react-toastify";
import { IEventMarkerStore } from "../../../document/EventMarkerStore";
import ExpressionField from "../../input/ExpressionField";
import ExpressionInputList from "../../input/ExpressionInputList";
import InputStyles from "../../input/InputList.module.css";
import ScopeSlider from "../ScopeSlider";
import styles from "../WaypointConfigPanel.module.css";
import { IHolonomicWaypointStore } from "../../../document/HolonomicWaypointStore";

type Props = { marker: IEventMarkerStore; points: IHolonomicWaypointStore[] };

type State = object;

const MarkerName = observer(function MarkerName({
  marker
}: {
  marker: IEventMarkerStore;
}) {
  const [name, setName] = useState(marker.name);
  useEffect(() => {
    setName(marker.name);
  }, [marker, marker.name]);
  return (
    <>
      <Tooltip disableInteractive title="Name of the marker">
        <span className={InputStyles.Title + " " + InputStyles.Tooltip}>
          Name
        </span>
      </Tooltip>
      <TextField
        inputProps={{ "aria-label": "Name" }}
        value={name}
        onChange={(event) => setName(event.target.value)}
        onBlur={() => {
          const trimmed = name.trim();
          if (!trimmed) {
            setName(marker.name);
            toast.error("Marker name cannot be empty.");
          } else {
            marker.setName(trimmed);
            setName(trimmed);
          }
        }}
        variant="standard"
        size="small"
        placeholder="Marker Name"
        sx={{ ".MuiInput-input": { paddingBottom: "0px" } }}
        onKeyDown={(event) => {
          if (
            event.key === "Enter" &&
            event.target instanceof HTMLInputElement
          ) {
            event.target.blur();
          }
        }}
      />
      <span />
      <span />
    </>
  );
});

class EventMarkerConfigPanel extends Component<Props, State> {
  state = {};

  render() {
    const marker = this.props.marker;
    const data = marker.from;
    let startIndex = (data.getTargetIndex() ?? -0.5) + 1;
    const points = this.props.points;
    const pointcount = points.length;
    if (data.target === "first") {
      startIndex = 0;
    }
    if (data.target === "last") {
      startIndex = pointcount + 1;
    }

    return (
      <div
        className={styles.WaypointPanel}
        style={{
          width: `min(80%, max(400px, calc(${pointcount} * 3ch + 8ch)))`,
          display: "flex",
          gap: "4px"
        }}
      >
        <ScopeSlider
          isRange={false}
          startIndex={startIndex}
          endIndex={startIndex}
          setRange={(selection) => {
            const lastIdx = pointcount + 1;
            const idx = selection[0];
            if (idx == 0) {
              data.setTarget("first");
            } else if (idx == lastIdx) {
              data.setTarget("last");
            } else {
              data.setTarget({
                uuid: points[idx - 1]?.uuid ?? ""
              });
            }
          }}
          sliderProps={{
            "aria-label": "Anchor",
            color: data.getTargetIndex() === undefined ? "error" : "primary"
          }}
          points={points}
        ></ScopeSlider>
        <ExpressionInputList>
          <MarkerName marker={marker} />
          <ExpressionField
            label="Offset"
            description="The marker's time offset before or after this waypoint"
            source={data.offset.exp}
            expectedType="Time"
            onCommit={(source) => data.offset.setSource(source)}
          />
        </ExpressionInputList>
        <FormControlLabel
          label="Enabled"
          control={
            <Checkbox
              checked={marker.enabled}
              onChange={(_, enabled) => marker.setEnabled(enabled)}
            />
          }
        />
      </div>
    );
  }
}
export default observer(EventMarkerConfigPanel);
