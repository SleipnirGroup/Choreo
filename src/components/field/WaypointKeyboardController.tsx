import hotkeys from "hotkeys-js";
import { isAlive } from "mobx-state-tree";
import { useEffect, useRef } from "react";
import { flushSync } from "react-dom";
import { toast } from "react-toastify";
import { doc, uiState } from "../../document/DocumentManager";
import { useExpressions } from "../../document/ExpressionContext";
import { literalPose } from "../../document/PoseExpressionStore";
import { rewriteWaypointPose } from "../../document/waypointPose";

const keys = "a,shift+a,d,shift+d,w,shift+w,s,shift+s,q,shift+q,e,shift+e";

export default function WaypointKeyboardController() {
  const expression = useExpressions();
  const latest = useRef(expression);
  latest.current = expression;
  const queue = useRef(Promise.resolve());

  useEffect(() => {
    let active = true;
    const blocked = (event: KeyboardEvent) =>
      uiState.mainMenuOpen ||
      uiState.robotConfigOpen ||
      uiState.variablesPanelOpen ||
      uiState.contextMenuMouseSelection ||
      (event.target instanceof Element &&
        event.target.closest("input[type='range'], [role='slider']"));
    const nudge = (event: KeyboardEvent) => {
      if (blocked(event)) return;
      const selected = doc.selectedSidebarItem;
      const client = latest.current.client;
      if (
        !selected ||
        !("pose" in selected) ||
        !client ||
        !latest.current.published
      ) {
        return;
      }
      event.preventDefault();
      const waypoint = selected;
      const path = doc.pathlist.activePathUUID;
      const revision = latest.current.variablesRevision;
      const key = event.key.toLowerCase();
      const id =
        key === "a" || key === "d"
          ? "x"
          : key === "w" || key === "s"
            ? "y"
            : "heading";
      const delta =
        id === "heading"
          ? (event.shiftKey ? Math.PI / 4 : Math.PI / 16) *
            (key === "q" ? 1 : -1)
          : (event.shiftKey ? 0.5 : 0.1) *
            (key === "d" || key === "w" ? 1 : -1);
      queue.current = queue.current
        .then(async () => {
          if (!active || !isAlive(waypoint)) {
            throw new Error("The waypoint changed before the keyboard edit.");
          }
          const source = waypoint.pose.exp;
          const current = () =>
            active &&
            isAlive(waypoint) &&
            waypoint.selected &&
            doc.pathlist.activePathUUID === path &&
            waypoint.pose.exp === source &&
            (waypoint.pose.draft ?? source) === source &&
            latest.current.client === client &&
            latest.current.isCurrent(revision);
          if (!current()) {
            throw new Error("The waypoint changed before the keyboard edit.");
          }
          const abort = new AbortController();
          const geometry = await client.analyzeGeometryHandles(
            source,
            abort.signal
          );
          const component = geometry.components.find((item) => item.id === id);
          if (geometry.type !== "Pose" || !component?.editable) {
            throw new Error(`The waypoint ${id} component cannot be edited.`);
          }
          const updated = await rewriteWaypointPose(
            client,
            geometry,
            [{ id, value: component.value + delta }],
            current
          );
          flushSync(() => {
            waypoint.pose.deserialize(updated.pose);
            waypoint.pose.setDraft(updated.pose.exp);
          });
        })
        .catch((error: unknown) => {
          toast.error(error instanceof Error ? error.message : String(error));
        });
    };
    const duplicate = (event: KeyboardEvent) => {
      if (blocked(event)) return;
      const path = doc.pathlist.paths.get(doc.pathlist.activePathUUID);
      if (!path) return;
      event.preventDefault();
      const selected = doc.selectedSidebarItem;
      const waypoint =
        selected &&
        "pose" in selected &&
        path.params.waypoints.includes(selected)
          ? selected
          : undefined;
      const source = waypoint?.pose.draft ?? waypoint?.pose.exp;
      const pose =
        waypoint && source !== undefined
          ? {
              exp: source,
              val: source === waypoint.pose.exp ? waypoint.pose.val : null
            }
          : literalPose(0, 0, 0);
      doc.setSelectedSidebarItem(path.addWaypoint({ pose }));
    };
    hotkeys(keys, nudge);
    hotkeys("f", duplicate);
    return () => {
      active = false;
      hotkeys.unbind(keys, nudge);
      hotkeys.unbind("f", duplicate);
    };
  }, []);
  return null;
}
