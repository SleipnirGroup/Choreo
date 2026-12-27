import { useEffect, useMemo, useRef, useState } from "react";
import { ToggleButton, ToggleButtonGroup, Tooltip } from "@mui/material";
import { observer } from "mobx-react";
import { toast } from "react-toastify";
import { ExpressionInput } from "@choreo/expression-ui";
import { createExpressionProvider } from "@choreo/expression-ui-lsp";
import type { Waypoint } from "@choreo/document";
import type { IProjectDocumentStore } from "../../document/ProjectDocumentStore";
import { useExpressions } from "../../document/ExpressionContext";
import { WaypointData } from "../../document/WaypointData";
import BooleanInput from "../input/BooleanInput";
import Input from "../input/Input";
import InputList from "../input/InputList";
import styles from "./WaypointConfigPanel.module.css";

export function useWaypointPreview({
  document,
  trajectoryId,
  waypointId
}: {
  document: IProjectDocumentStore;
  trajectoryId: string;
  waypointId: string;
}) {
  const expression = useExpressions();
  const entry = document.trajectories.get(trajectoryId);
  const points = entry?.document.params.waypoints;
  const index = points?.findIndex((point) => point.uuid === waypointId) ?? -1;
  const waypoint = index < 0 ? undefined : points?.[index];
  const source = waypoint?.pose.exp;
  const sessionRevision = document.sessionRevision;
  const variablesRevision = document.variablesRevision;
  const published = useRef(expression.published);
  published.current = expression.published;
  const [previewError, setPreviewError] = useState<{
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
        ?.document.params.waypoints.find((point) => point.uuid === waypointId)
        ?.pose.exp === source;
    void client.analyze(source, abort.signal).then(
      (analysis) => {
        if (!current()) return;
        const value = analysis.preview?.value;
        if (
          analysis.status !== "valid" ||
          analysis.preview?.type !== "Pose" ||
          !value ||
          typeof value !== "object" ||
          !("translation" in value) ||
          !("rotation" in value) ||
          !value.translation ||
          typeof value.translation !== "object" ||
          !("x" in value.translation) ||
          !("y" in value.translation) ||
          !value.rotation ||
          typeof value.rotation !== "object" ||
          !("radians" in value.rotation) ||
          typeof value.translation.x !== "number" ||
          typeof value.translation.y !== "number" ||
          typeof value.rotation.radians !== "number" ||
          !Number.isFinite(value.translation.x) ||
          !Number.isFinite(value.translation.y) ||
          !Number.isFinite(value.rotation.radians)
        ) {
          setPreviewError({
            source,
            revision: variablesRevision,
            message:
              analysis.diagnostic?.message ??
              "Waypoint expression does not evaluate to a Pose."
          });
          return;
        }
        try {
          document.cacheWaypointPose(trajectoryId, waypointId, source, {
            translation: { x: value.translation.x, y: value.translation.y },
            rotation: { radians: value.rotation.radians }
          });
          setPreviewError(undefined);
        } catch (error) {
          setPreviewError({
            source,
            revision: variablesRevision,
            message: error instanceof Error ? error.message : String(error)
          });
        }
      },
      (error: unknown) => {
        if (current()) {
          setPreviewError({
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
    sessionRevision,
    source,
    trajectoryId,
    variablesRevision,
    waypointId
  ]);
  return previewError &&
    previewError.source === source &&
    previewError.revision === variablesRevision
    ? previewError.message
    : undefined;
}

export default observer(function WaypointEditor({
  document,
  trajectoryId,
  waypointId,
  onDraftChange
}: {
  document: IProjectDocumentStore;
  trajectoryId: string;
  waypointId: string;
  onDraftChange: (draft: string) => void;
}) {
  const expression = useExpressions();
  const trajectory = document.trajectories.get(trajectoryId)?.document;
  const points = trajectory?.params.waypoints;
  const index = points?.findIndex((point) => point.uuid === waypointId) ?? -1;
  const waypoint = index < 0 ? undefined : points?.[index];
  const previewError = useWaypointPreview({
    document,
    trajectoryId,
    waypointId
  });
  const provider = useMemo(
    () =>
      expression.client
        ? createExpressionProvider({
            client: expression.client,
            expectedType: "Pose"
          })
        : undefined,
    [expression.client, expression.published, document.variablesRevision]
  );
  if (!waypoint || !points) return null;
  const isLast = index === points.length - 1;
  const snapshotPoints = trajectory?.snapshot?.waypoints;
  const snapshotIndex =
    snapshotPoints?.findIndex((point) => point.uuid === waypointId) ?? -1;
  const generatedIntervals =
    snapshotIndex >= 0 &&
    !isLast &&
    snapshotPoints?.[snapshotIndex + 1]?.uuid === points[index + 1].uuid
      ? (trajectory?.output?.intervals[snapshotIndex] ?? null)
      : null;
  const waypointType = waypoint.fixTranslation
    ? waypoint.fixHeading
      ? 0
      : 1
    : waypoint.fixHeading
      ? 3
      : 2;
  const edit = (change: (point: Waypoint) => void) => {
    document.editTrajectory(trajectoryId, (draft) => {
      const current = draft.params.waypoints.find(
        (point) => point.uuid === waypointId
      );
      if (!current) throw new Error("Waypoint no longer exists");
      change(current);
    });
  };
  return (
    <div className={styles.WaypointPanel}>
      <ExpressionInput
        label="Pose"
        showPreview={false}
        ariaLabel={`Waypoint ${index + 1} pose`}
        value={waypoint.pose.exp}
        provider={provider}
        onDraftChange={onDraftChange}
        onCommit={(source) =>
          edit((current) => {
            if (current.pose.exp !== waypoint.pose.exp) {
              throw new Error("The waypoint expression changed while editing.");
            }
            current.pose.exp = source;
          })
        }
      />
      {!expression.published && expression.hasPublished && (
        <span role="status">Preview uses the previous valid variables.</span>
      )}
      {previewError && (
        <span role="alert">Waypoint preview: {previewError}</span>
      )}
      <span style={{ display: "flex", gap: 8, paddingTop: 8 }}>
        <InputList>
          <Input
            title="Intervals"
            suffix=""
            showCheckbox={!isLast}
            enabled={waypoint.overrideIntervals && !isLast}
            showNumberWhenDisabled={!isLast}
            setEnabled={(enabled) =>
              edit((current) => {
                current.overrideIntervals = enabled;
              })
            }
            maxWidthCharacters={4}
            number={
              waypoint.overrideIntervals
                ? waypoint.intervals
                : generatedIntervals
            }
            roundingPrecision={0}
            setNumber={(count) => {
              if (!Number.isSafeInteger(count) || count < 1) {
                toast.error("Intervals must be a positive whole number.");
                return;
              }
              edit((current) => {
                current.intervals = count;
              });
            }}
            titleTooltip={
              waypoint.overrideIntervals
                ? "Manual interval count. Ten intervals produce eleven samples, including both waypoints."
                : "Automatic count from the last generated output; blank until this segment has been generated."
            }
          />
          <BooleanInput
            title="Split"
            enabled={!isLast && index !== 0}
            value={waypoint.split}
            setValue={(split) =>
              edit((current) => {
                current.split = split;
              })
            }
            titleTooltip="Split trajectory at this point. Does not force stopping."
          />
        </InputList>
        <ToggleButtonGroup
          aria-label="Waypoint type"
          size="small"
          sx={{ margin: "auto" }}
          exclusive
          value={waypointType}
          onChange={(_event, selection: number | null) => {
            if (selection === null) return;
            edit((current) => {
              current.fixHeading = selection === 0 || selection === 3;
              current.fixTranslation = selection === 0 || selection === 1;
            });
          }}
        >
          {Object.values(WaypointData).map((item) => (
            <ToggleButton
              key={item.index}
              value={item.index}
              aria-label={item.name}
              sx={{
                color: "var(--accent-purple)",
                "&.Mui-selected": { color: "var(--select-yellow)" }
              }}
            >
              <Tooltip title={item.name} disableInteractive>
                <span>{item.icon}</span>
              </Tooltip>
            </ToggleButton>
          ))}
        </ToggleButtonGroup>
        <div
          style={{
            width: 24,
            padding: 7,
            background: "var(--darker-purple)",
            borderRadius: 8,
            fontWeight: "bolder",
            display: "flex",
            flexDirection: "column",
            justifyContent: "center",
            boxSizing: "content-box",
            textAlign: "center"
          }}
        >
          {index + 1}
        </div>
      </span>
    </div>
  );
});
