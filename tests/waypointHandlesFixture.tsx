import { createRoot } from "react-dom/client";
import { toast } from "react-toastify";
import { ExpressionProvider } from "../src/document/ExpressionContext";
import { Commands } from "../src/document/tauriCommands";
import { doc } from "../src/document/DocumentManager";
import { newProject, newTrajectory } from "../src/document/DocumentFiles";
import { RobotConfigProvider } from "../src/components/config/robotconfig/RobotConfigSummary";
import OverlayWaypoint from "../src/components/field/svg/OverlayWaypoint";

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
    } else if (request.method === "choreo/evaluateConfig") {
      queueMicrotask(() =>
        reply({
          driveType: "Differential",
          mass: 50,
          inertia: 6,
          gearing: 6.75,
          radius: 0.05,
          cof: 1.5,
          differential: { trackwidth: 0.6 },
          bumpers: {
            vertices: [
              { x: 0.5, y: 0.4 },
              { x: 0.5, y: -0.4 },
              { x: -0.5, y: -0.4 },
              { x: -0.5, y: 0.4 }
            ]
          },
          motor: {
            freeSpeed: 600,
            stallTorque: 7,
            kT: 0.02,
            kV: 0.02,
            supplyLimit: 80,
            statorLimit: 60
          }
        })
      );
    } else {
      throw new Error(`Unexpected expression request: ${request.method}`);
    }
  }
  close() {
    this.readyState = 3;
    this.dispatchEvent(new Event("close"));
  }
}

function Fixture() {
  const waypoint = doc.pathlist.activePath.params.waypoints[0];
  return (
    <>
      <button onClick={() => waypoint.pose.setDraft("unfinished(")}>
        Edit draft
      </button>
      <button onClick={() => waypoint.pose.setSource(changed)}>
        Change waypoint
      </button>
      <svg viewBox="-2 -2 4 4">
        <OverlayWaypoint waypoint={waypoint} index={0} />
      </svg>
    </>
  );
}

export function mountWaypointHandles(lockComponents = false) {
  locked = lockComponents;
  Reflect.set(window, "WebSocket", MockSocket);
  Commands.expressionServiceUrl = async () => "ws://mock";
  doc.replace({
    project: newProject("Project"),
    variablesSource: "",
    trajectories: [{ fileName: "Path.traj", document: trajectory }]
  });
  doc.setSelectedSidebarItem(doc.pathlist.activePath.params.waypoints[0]);
  toast.error = (message) => {
    editError = String(message);
    return "geometry-error";
  };
  createRoot(document.getElementById("root")!).render(
    <ExpressionProvider document={doc}>
      <RobotConfigProvider document={doc}>
        <Fixture />
      </RobotConfigProvider>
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
  return doc.pathlist.paths.get(trajectory.uuid)!.file.params.waypoints[0].pose;
}

export function waypointEditError() {
  return editError;
}
