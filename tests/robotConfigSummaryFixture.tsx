import { createRoot } from "react-dom/client";
import { ExpressionProvider } from "../src/document/ExpressionContext";
import { Commands } from "../src/document/tauriCommands";
import {
  createProjectDocument,
  newProject
} from "../src/document/ProjectDocumentStore";
import RobotConfigSummary from "../src/components/config/robotconfig/RobotConfigSummary";

const documentStore = createProjectDocument({
  project: newProject("Project"),
  variablesSource: "initial",
  trajectories: []
});
let source = "";
let pending: (() => void) | undefined;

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
      source = request.params.source;
      queueMicrotask(() =>
        reply({
          diagnostics:
            source === "invalid"
              ? [{ message: "Invalid source", start: 0, end: 1 }]
              : []
        })
      );
    } else if (request.method === "choreo/evaluateConfig") {
      const mass = source === "initial" ? 50 : 75;
      pending = () =>
        reply({
          driveType: "Differential",
          mass,
          inertia: 6,
          gearing: 6.75,
          radius: 0.05,
          cof: 1.5,
          differential: { trackwidth: 0.6 },
          bumpers: {
            vertices: [
              { x: 1, y: 1 },
              { x: 1, y: -1 },
              { x: -1, y: -1 },
              { x: -1, y: 1 }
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
        });
    } else {
      throw new Error(`Unexpected expression request: ${request.method}`);
    }
  }
  close() {
    this.readyState = 3;
    this.dispatchEvent(new Event("close"));
  }
}

export function mountRobotConfigSummary() {
  Reflect.set(window, "WebSocket", MockSocket);
  Commands.expressionServiceUrl = async () => "ws://mock";
  createRoot(document.getElementById("root")!).render(
    <ExpressionProvider document={documentStore}>
      <button onClick={() => documentStore.setVariablesSource("invalid")}>
        Invalid source
      </button>
      <button onClick={() => documentStore.setVariablesSource("updated")}>
        Updated source
      </button>
      <RobotConfigSummary document={documentStore} />
    </ExpressionProvider>
  );
}

export function evaluationPending() {
  return pending !== undefined;
}

export function finishEvaluation() {
  if (!pending) throw new Error("No evaluation pending");
  const finish = pending;
  pending = undefined;
  finish();
}
