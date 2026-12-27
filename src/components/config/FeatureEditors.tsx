import { useEffect, useMemo, useRef, useState } from "react";
import { Checkbox, FormControlLabel, TextField, Tooltip } from "@mui/material";
import { observer } from "mobx-react";
import { toast } from "react-toastify";
import { ExpressionInput } from "@choreo/expression-ui";
import { createExpressionProvider } from "@choreo/expression-ui-lsp";
import { dimensionsEqual } from "@choreo/expression-lsp";
import type {
  Constraint,
  EventMarker,
  TrajectoryFile,
  WaypointID
} from "@choreo/document";
import {
  anchorTime,
  type IProjectDocumentStore
} from "../../document/ProjectDocumentStore";
import { useExpressions } from "../../document/ExpressionContext";
import ScopeSlider from "./ScopeSlider";
import ExpressionInputList from "../input/ExpressionInputList";
import inputStyles from "../input/InputList.module.css";
import styles from "./WaypointConfigPanel.module.css";

function ScopePicker({
  label,
  value,
  end,
  trajectory,
  onChange
}: {
  label: string;
  value: WaypointID;
  end?: WaypointID;
  trajectory: TrajectoryFile;
  onChange: (value: WaypointID, end?: WaypointID) => void;
}) {
  const points = trajectory.params.waypoints;
  const indexOf = (id: WaypointID) => {
    if (id === "first") return 0;
    if (id === "last") return points.length + 1;
    const index = points.findIndex((point) => point.uuid === id.uuid);
    return index < 0 ? undefined : index + 1;
  };
  const fromIndex = indexOf(value);
  const toIndex = end === undefined ? undefined : indexOf(end);
  const idAt = (index: number): WaypointID => {
    if (index === 0) return "first";
    if (index === points.length + 1) return "last";
    const point = points[index - 1];
    if (!point) throw new Error("Invalid waypoint scope.");
    return { uuid: point.uuid };
  };
  const missing =
    fromIndex === undefined || (end !== undefined && toIndex === undefined);
  return (
    <>
      <ScopeSlider
        isRange={end !== undefined}
        startIndex={fromIndex ?? 0}
        endIndex={toIndex ?? points.length + 1}
        points={points}
        setRange={(selection) => {
          onChange(
            idAt(selection[0]),
            selection.length === 2 ? idAt(selection[1]) : undefined
          );
        }}
        sliderProps={{
          color: missing ? "error" : "primary",
          getAriaLabel: (index) =>
            end === undefined
              ? label
              : `${label} ${index === 0 ? "start" : "end"}`,
          getAriaValueText: (index) =>
            index === 0
              ? "Start"
              : index === points.length + 1
                ? "End"
                : `Waypoint ${index}`
        }}
      />
      {missing && (
        <span role="alert">{label} references a missing waypoint.</span>
      )}
    </>
  );
}

export function ExpressionField({
  label,
  description,
  source,
  expectedType,
  onDraftChange,
  onCommit
}: {
  label: string;
  description?: string;
  source: string;
  expectedType?: string;
  onDraftChange?: (source: string) => void;
  onCommit: (source: string) => void;
}) {
  const expression = useExpressions();
  const provider = useMemo(
    () =>
      expression.client
        ? createExpressionProvider({ client: expression.client, expectedType })
        : undefined,
    [expression.client, expression.published, expectedType]
  );
  return (
    <>
      <Tooltip title={description ?? ""}>
        <span className={inputStyles.Title}>{label}</span>
      </Tooltip>
      <ExpressionInput
        ariaLabel={label}
        showPreview={false}
        value={source}
        provider={provider}
        onDraftChange={onDraftChange}
        onCommit={onCommit}
      />
    </>
  );
}

export const ConstraintEditor = observer(function ConstraintEditor({
  document,
  trajectoryId,
  constraintId,
  onDraftChange
}: {
  document: IProjectDocumentStore;
  trajectoryId: string;
  constraintId: string;
  onDraftChange?: (field: "target" | "heading", source: string) => void;
}) {
  const trajectory = document.trajectories.get(trajectoryId)?.document;
  const constraint = trajectory?.params.constraints.find(
    (item) => item.uuid === constraintId
  );
  if (!trajectory || !constraint) return null;
  const edit = (change: (item: Constraint) => void) =>
    document.editTrajectory(trajectoryId, (draft) => {
      const current = draft.params.constraints.find(
        (item) => item.uuid === constraintId
      );
      if (!current) throw new Error("Constraint no longer exists");
      change(current);
    });
  const data = constraint.data;
  return (
    <div
      className={styles.WaypointPanel}
      style={{
        width: `min(80%, max(300px, calc(${trajectory.params.waypoints.length} * 3ch + 8ch)))`
      }}
    >
      <ScopePicker
        label="Constraint scope"
        value={constraint.from}
        end={constraint.to}
        trajectory={trajectory}
        onChange={(value, end) =>
          edit((item) => {
            item.from = value;
            if (end === undefined) delete item.to;
            else item.to = end;
          })
        }
      />
      <ExpressionInputList>
        {"max" in data && (
          <ExpressionField
            label={
              data.type === "MaxLinearVelocity"
                ? "Max Velocity"
                : data.type === "MaxLinearAcceleration"
                  ? "Max Acceleration"
                  : "Max Angular Velocity"
            }
            description={
              data.type === "MaxLinearVelocity"
                ? "Maximum linear velocity of the robot chassis"
                : data.type === "MaxLinearAcceleration"
                  ? "Maximum linear acceleration of the robot chassis"
                  : "Maximum angular velocity of the robot chassis"
            }
            source={data.max.exp}
            onCommit={(source) =>
              edit((item) => {
                if (!("max" in item.data) || item.data.max.exp !== data.max.exp)
                  throw new Error("Constraint changed while editing");
                item.data.max.exp = source;
              })
            }
          />
        )}
        {data.type === "PointAt" && (
          <ExpressionField
            label="Target"
            description="The field position the robot should face"
            source={data.target.exp}
            expectedType="Translation"
            onDraftChange={(source) => onDraftChange?.("target", source)}
            onCommit={(source) => {
              edit((item) => {
                if (
                  item.data.type !== "PointAt" ||
                  item.data.target.exp !== data.target.exp
                )
                  throw new Error("Constraint changed while editing");
                item.data.target.exp = source;
              });
              onDraftChange?.("target", source);
            }}
          />
        )}
        {(data.type === "PointAt" || data.type === "Heading") && (
          <>
            <ExpressionField
              label="Heading"
              description="The robot-local direction that should face the target, or the required field heading"
              source={data.heading.exp}
              expectedType="Rotation"
              onDraftChange={(source) => onDraftChange?.("heading", source)}
              onCommit={(source) => {
                edit((item) => {
                  if (
                    (item.data.type !== "PointAt" &&
                      item.data.type !== "Heading") ||
                    item.data.heading.exp !== data.heading.exp
                  )
                    throw new Error("Constraint changed while editing");
                  item.data.heading.exp = source;
                });
                onDraftChange?.("heading", source);
              }}
            />
            <ExpressionField
              label="Tolerance"
              description="The allowable heading deviation"
              source={data.tolerance.exp}
              onCommit={(source) =>
                edit((item) => {
                  if (
                    (item.data.type !== "PointAt" &&
                      item.data.type !== "Heading") ||
                    item.data.tolerance.exp !== data.tolerance.exp
                  )
                    throw new Error("Constraint changed while editing");
                  item.data.tolerance.exp = source;
                })
              }
            />
          </>
        )}
      </ExpressionInputList>
    </div>
  );
});

export function useMarkerOffsetPreview({
  document,
  trajectoryId,
  markerId
}: {
  document: IProjectDocumentStore;
  trajectoryId: string;
  markerId: string;
}) {
  const trajectory = document.trajectories.get(trajectoryId)?.document;
  const marker = trajectory?.events.find((item) => item.uuid === markerId);
  const expression = useExpressions();
  const source = marker?.from.offset.exp;
  const sessionRevision = document.sessionRevision;
  const variablesRevision = document.variablesRevision;
  const published = useRef(expression.published);
  published.current = expression.published;
  const [offsetError, setOffsetError] = useState<{
    source: string;
    revision: number;
    message: string;
  }>();
  useEffect(() => {
    const client = expression.client;
    if (!client || !expression.published || source === undefined) return;
    const abort = new AbortController();
    const current = () =>
      !abort.signal.aborted &&
      published.current &&
      document.sessionRevision === sessionRevision &&
      document.variablesRevision === variablesRevision &&
      document.trajectories
        .get(trajectoryId)
        ?.document.events.find((item) => item.uuid === markerId)?.from.offset
        .exp === source;
    void client.analyze(source, abort.signal).then(
      (analysis) => {
        if (!current()) return;
        const preview = analysis.preview;
        if (
          analysis.status !== "valid" ||
          preview?.type !== "Quantity" ||
          typeof preview.value !== "number" ||
          !Number.isFinite(preview.value) ||
          !preview.dimension ||
          !dimensionsEqual(preview.dimension, { second: 1 })
        ) {
          const cached = document.trajectories
            .get(trajectoryId)
            ?.document.events.find((item) => item.uuid === markerId)?.from
            .offset.val;
          setOffsetError({
            source,
            revision: variablesRevision,
            message: `${analysis.diagnostic?.message ?? "Offset must evaluate to a time."} ${
              cached == null
                ? "The marker is skipped until a valid offset is available."
                : "Playback uses the last valid offset."
            }`
          });
          return;
        }
        try {
          document.cacheMarkerOffset(
            trajectoryId,
            markerId,
            source,
            preview.value
          );
          setOffsetError(undefined);
        } catch (error) {
          setOffsetError({
            source,
            revision: variablesRevision,
            message: error instanceof Error ? error.message : String(error)
          });
        }
      },
      (error: unknown) => {
        if (current()) {
          setOffsetError({
            source,
            revision: variablesRevision,
            message: error instanceof Error ? error.message : String(error)
          });
        }
      }
    );
    return () => abort.abort();
  }, [
    document,
    expression.client,
    expression.published,
    markerId,
    sessionRevision,
    source,
    trajectoryId,
    variablesRevision
  ]);
  return offsetError &&
    offsetError.source === source &&
    offsetError.revision === variablesRevision
    ? offsetError.message
    : undefined;
}

export const EventMarkerEditor = observer(function EventMarkerEditor({
  document,
  trajectoryId,
  markerId
}: {
  document: IProjectDocumentStore;
  trajectoryId: string;
  markerId: string;
}) {
  const trajectory = document.trajectories.get(trajectoryId)?.document;
  const marker = trajectory?.events.find((item) => item.uuid === markerId);
  const offsetError = useMarkerOffsetPreview({
    document,
    trajectoryId,
    markerId
  });
  const [name, setName] = useState(marker?.name ?? "");
  useEffect(() => {
    if (marker) setName(marker.name);
  }, [marker?.name]);
  if (!trajectory || !marker) return null;
  const edit = (change: (item: EventMarker, path: TrajectoryFile) => void) =>
    document.editTrajectory(trajectoryId, (draft) => {
      const current = draft.events.find((item) => item.uuid === markerId);
      if (!current) throw new Error("Marker no longer exists");
      change(current, draft);
    });
  return (
    <div
      className={styles.WaypointPanel}
      style={{
        width: `min(80%, max(400px, calc(${trajectory.params.waypoints.length} * 3ch + 8ch)))`,
        gap: 4
      }}
    >
      <ScopePicker
        label="Anchor"
        value={marker.from.target}
        trajectory={trajectory}
        onChange={(value) =>
          edit((item, path) => {
            item.from.target = value;
            item.from.targetTime = anchorTime(path, value);
          })
        }
      />
      <ExpressionInputList>
        <span className={inputStyles.Title}>Name</span>
        <TextField
          inputProps={{ "aria-label": "Name" }}
          size="small"
          variant="standard"
          value={name}
          onChange={(event) => setName(event.target.value)}
          onBlur={() => {
            const trimmed = name.trim();
            if (!trimmed) {
              setName(marker.name);
              toast.error("Marker name cannot be empty.");
            } else {
              edit((item) => (item.name = trimmed));
              setName(trimmed);
            }
          }}
          onKeyDown={(event) => {
            if (
              event.key === "Enter" &&
              event.target instanceof HTMLInputElement
            )
              event.target.blur();
          }}
        />
        <span />
        <span />
        <ExpressionField
          label="Offset"
          source={marker.from.offset.exp}
          onCommit={(source) =>
            edit((item) => {
              if (item.from.offset.exp !== marker.from.offset.exp)
                throw new Error("Marker changed while editing");
              item.from.offset.exp = source;
            })
          }
        />
      </ExpressionInputList>
      <FormControlLabel
        label="Enabled"
        control={
          <Checkbox
            checked={marker.enabled}
            onChange={(_, enabled) => edit((item) => (item.enabled = enabled))}
          />
        }
      />
      {offsetError && <span role="alert">Marker offset: {offsetError}</span>}
    </div>
  );
});
