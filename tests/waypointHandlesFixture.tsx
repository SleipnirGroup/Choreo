import { useEffect, useRef, useState } from "react";
import { createRoot } from "react-dom/client";
import { observer } from "mobx-react";
import { toast } from "react-toastify";
import { ExpressionProvider } from "../src/document/ExpressionContext";
import { Commands } from "../src/document/tauriCommands";
import {
  createProjectDocument,
  newProject,
  newTrajectory
} from "../src/document/ProjectDocumentStore";
import WaypointHandles from "../src/components/field/svg/WaypointHandles";

const original = "Pose(0 m, 0 m, 0 rad)";
const changed = "Pose(2 m, 0 m, 0 rad)";
const rewritten = "Pose(1 m, 0 m, 0 rad)";
const trajectory = newTrajectory("Path");
trajectory.params.waypoints.push({
  uuid: crypto.randomUUID(),
  pose: {
    exp: original,
    val: { translation: { x: 0, y: 0 }, rotation: { radians: 0 } }
  },
  intervals: 10,
  overrideIntervals: false,
  fixTranslation: true,
  fixHeading: true,
  split: false
});
const waypointId = trajectory.params.waypoints[0].uuid;
const documentStore = createProjectDocument({
  project: newProject("Project"),
  variablesSource: "",
  trajectories: [{ fileName: "Path.traj", document: trajectory }]
});
let finishEdit: (() => void) | undefined;
let editError = "";
let locked = false;

class MockSocket extends EventTarget {
  static OPEN = 1;
  readyState = 0;
  constructor() {
    super();
    queueMicrotask(() => {
      this.readyState = MockSocket.OPEN;
      this.dispatchEvent(new Event("open"));
    });
  }
  send(raw: string) {
    const request = JSON.parse(raw);
    if (request.id === undefined) return;
    const reply = (result: unknown) =>
      this.dispatchEvent(
        new MessageEvent("message", {
          data: JSON.stringify({ jsonrpc: "2.0", id: request.id, result })
        })
      );
    if (request.method === "initialize") {
      queueMicrotask(() => reply({}));
    } else if (request.method === "expression/setVariableDocument") {
      queueMicrotask(() => reply({ diagnostics: [] }));
    } else if (request.method === "expression/analyzeGeometryHandles") {
      const x = request.params.expression === rewritten ? 1 : 0;
      queueMicrotask(() =>
        reply({
          handleId: crypto.randomUUID(),
          type: "Pose",
          representation: "standard",
          canInsertVertex: false,
          components: [
            { id: "x", value: x, editable: !locked, reason: "" },
            { id: "y", value: 0, editable: !locked, reason: "" },
            { id: "heading", value: 0, editable: !locked, reason: "" }
          ]
        })
      );
    } else if (request.method === "expression/editGeometryHandle") {
      finishEdit = () => reply({ expression: rewritten });
    } else {
      throw new Error(`Unexpected expression request: ${request.method}`);
    }
  }
  close() {
    this.readyState = 3;
    this.dispatchEvent(new Event("close"));
  }
}

const Fixture = observer(function Fixture() {
  const frame = useRef<SVGGElement | null>(null);
  const source = documentStore.trajectories.get(trajectory.uuid)!.document
    .params.waypoints[0].pose.exp;
  const [draft, setDraft] = useState(source);
  useEffect(() => setDraft(source), [source]);
  return (
    <>
      <button onClick={() => setDraft("unfinished(")}>Edit draft</button>
      <button
        onClick={() =>
          documentStore.editTrajectory(trajectory.uuid, (path) => {
            path.params.waypoints[0].pose.exp = changed;
          })
        }
      >
        Change waypoint
      </button>
      <svg viewBox="-2 -2 4 4">
        <g ref={frame}>
          <WaypointHandles
            document={documentStore}
            trajectoryId={trajectory.uuid}
            waypointId={waypointId}
            frame={frame}
            draft={draft}
            index={0}
            count={1}
            bumpers={[
              { x: 0.5, y: 0.4 },
              { x: 0.5, y: -0.4 },
              { x: -0.5, y: -0.4 },
              { x: -0.5, y: 0.4 }
            ]}
          />
        </g>
      </svg>
    </>
  );
});

export function mountWaypointHandles(lockComponents = false) {
  locked = lockComponents;
  Reflect.set(window, "WebSocket", MockSocket);
  Commands.expressionServiceUrl = async () => "ws://mock";
  toast.error = (message) => {
    editError = String(message);
    return "geometry-error";
  };
  createRoot(document.getElementById("root")!).render(
    <ExpressionProvider document={documentStore}>
      <Fixture />
    </ExpressionProvider>
  );
}

export function editPending() {
  return finishEdit !== undefined;
}

export function finishWaypointEdit() {
  if (!finishEdit) throw new Error("No geometry edit pending");
  const finish = finishEdit;
  finishEdit = undefined;
  finish();
}

export function waypointPose() {
  return documentStore.trajectories.get(trajectory.uuid)!.document.params
    .waypoints[0].pose;
}

export function waypointEditError() {
  return editError;
}
