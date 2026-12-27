import { ToggleButton, ToggleButtonGroup, Tooltip } from "@mui/material";
import { observer } from "mobx-react";
import { isAlive } from "mobx-state-tree";
import { Component, ReactElement } from "react";
import { toast } from "react-toastify";
import { IHolonomicWaypointStore } from "../../document/HolonomicWaypointStore";
import { WaypointData } from "../../document/UIData";
import BooleanInput from "../input/BooleanInput";
import ExpressionField from "../input/ExpressionField";
import ExpressionInputList from "../input/ExpressionInputList";
import Input from "../input/Input";
import InputList from "../input/InputList";
import styles from "./WaypointConfigPanel.module.css";
import { doc } from "../../document/DocumentManager";

type Props = { waypoint: IHolonomicWaypointStore | null; index: number };

type State = object;

class WaypointPanel extends Component<Props, State> {
  state = {};

  isWaypointNonNull(
    point: IHolonomicWaypointStore | null
  ): point is IHolonomicWaypointStore {
    return (point as IHolonomicWaypointStore) !== null;
  }
  render() {
    const { waypoint } = this.props;
    const waypointType = this.props.waypoint?.type;
    if (this.isWaypointNonNull(waypoint)) {
      const source = waypoint.pose.exp;
      const path = doc.pathlist.activePath;
      const points = path.params.waypoints;
      const snapshotIndex = path.snapshot?.waypoints.findIndex(
        (point) => point.uuid === waypoint.uuid
      ) ?? -1;
      const generatedIntervals =
        snapshotIndex >= 0 &&
        !waypoint.isLast() &&
        path.snapshot?.waypoints[snapshotIndex + 1]?.uuid ===
          points[this.props.index + 1]?.uuid
          ? (path.trajectory.intervals[snapshotIndex] ?? null)
          : null;
      return (
        <div className={styles.WaypointPanel}>
          <span>
            <ExpressionInputList>
              <ExpressionField
                label="Pose"
                ariaLabel={`Waypoint ${this.props.index + 1} pose`}
                source={source}
                expectedType="Pose"
                onDraftChange={waypoint.pose.setDraft}
                onCommit={(next) => {
                  if (!isAlive(waypoint) || waypoint.pose.exp !== source) {
                    throw new Error("The waypoint expression changed while editing.");
                  }
                  waypoint.pose.setSource(next);
                }}
              />
            </ExpressionInputList>
          </span>

          <span
            style={{
              display: "flex",
              flexDirection: "row",
              gap: "8px",
              paddingTop: "8px"
            }}
          >
            <InputList>
              <Input
                title="Intervals"
                suffix=""
                showCheckbox={!waypoint.isLast()}
                enabled={waypoint.overrideIntervals && !waypoint.isLast()}
                showNumberWhenDisabled={!waypoint.isLast()}
                setEnabled={(e) => {
                  waypoint.setOverrideIntervals(e);
                }}
                maxWidthCharacters={4}
                number={
                  waypoint.overrideIntervals
                    ? waypoint.intervals
                    : generatedIntervals
                }
                roundingPrecision={0}
                setNumber={(num) => {
                  if (!Number.isSafeInteger(num) || num < 1) {
                    toast.error("Intervals must be a positive whole number.");
                    return;
                  }
                  waypoint.setIntervals(num);
                }}
                titleTooltip="Override the number of intervals between this and the next waypoint. Ten intervals produce eleven samples, including both waypoints."
              ></Input>
              <BooleanInput
                title={"Split"}
                enabled={!waypoint.isLast() && this.props.index !== 0}
                value={waypoint.split}
                setValue={(s) => waypoint.setSplit(s)}
                titleTooltip="Split trajectory at this point. Does not force stopping."
              ></BooleanInput>
            </InputList>
            <span style={{ flexGrow: 1 }}></span>
            <ToggleButtonGroup
              sx={{ marginInline: "auto", marginBlock: "auto" }}
              size="small"
              exclusive
              value={waypointType}
              onChange={(_e, newSelection) => {
                if (newSelection !== null) waypoint.setType(newSelection);
              }}
            >
              {Object.entries(WaypointData).map((entry) => {
                const waypoint: {
                  index: number;
                  name: string;
                  icon: ReactElement;
                } = entry[1];
                return (
                  <Tooltip
                    disableInteractive
                    key={waypoint.index}
                    //@ts-expect-error We need the value for the toggle group
                    value={waypoint.index}
                    title={waypoint.name}
                  >
                    <ToggleButton
                      value={waypoint.index}
                      aria-label={waypoint.name}
                      sx={{
                        color: "var(--accent-purple)",
                        "&.Mui-selected": {
                          color: "var(--select-yellow)"
                        }
                      }}
                    >
                      {waypoint.icon}
                    </ToggleButton>
                  </Tooltip>
                );
              })}
            </ToggleButtonGroup>
            <div
              style={{
                width: "24px",
                padding: "7px",
                background: "var(--darker-purple)",
                borderRadius: "8px",
                fontWeight: "bolder",
                fontSize: "1em",
                display: "flex",
                flexDirection: "column",
                justifyContent: "center",
                boxSizing: "content-box",
                textAlign: "center"
              }}
            >
              <div>{this.props.index + 1}</div>
            </div>
          </span>
        </div>
      );
    }
  }
}
export default observer(WaypointPanel);
