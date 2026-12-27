import { createRoot } from "react-dom/client";
import { mockIPC, mockWindows } from "@tauri-apps/api/mocks";
import { emit } from "@tauri-apps/api/event";
import { toast } from "react-toastify";

const saved = new Map<string, unknown>();
const javaFiles = new Map<string, string>();
let failProjectWrites = false;
let projectWriteFailures = 0;
let failTrajectoryDeletes = false;
let projectWritesHeld = false;
const pendingProjectWrites: (() => void)[] = [];
let javaWriteCount = 0;
let javaWritesHeld = false;
const pendingJavaWrites: (() => void)[] = [];
let requestedFileCount = 0;
const generatedNames: string[] = [];
let generatorsHeld = false;
const pendingGenerators = new Map<
  number,
  { resolve: () => void; reject: () => void }
>();
const cancelledGenerators: number[] = [];
let root = "";
let checkMissingMass = false;
let variableSource = "";
const heldAnalyses = new Set<string>();
const pendingAnalyses: { source: string; reply: () => void }[] = [];
const geometrySources = new Map<string, string>();
function parseGeometry(source: string) {
  const pose = /^Pose\(([-.\d]+) m, ([-.\d]+) m, ([-.\d]+) rad\)$/.exec(source);
  if (pose)
    return {
      type: "Pose",
      values: {
        x: Number(pose[1]),
        y: Number(pose[2]),
        heading: Number(pose[3])
      }
    };
  const translation = /^Translation\(([-.\d]+) m, ([-.\d]+) m\)$/.exec(source);
  if (translation)
    return {
      type: "Translation",
      values: { x: Number(translation[1]), y: Number(translation[2]) }
    };
  const rotation = /^Rotation\(([-.\d]+) rad\)$/.exec(source);
  if (rotation)
    return { type: "Rotation", values: { heading: Number(rotation[1]) } };
  return undefined;
}
let holdGeometry = false;
let geometryLocked = false;
const pendingGeometry: (() => void)[] = [];
let capturedError = "";
const requestedFile = "C:\\project\\Project.chor";
let diagnosticReport: unknown;
const robot = {
  driveType: "Swerve",
  mass: 50,
  inertia: 6,
  gearing: 6.75,
  radius: 0.05,
  cof: 1.5,
  swerve: {
    positions: {
      vertices: [
        { x: 1, y: 1 },
        { x: 1, y: -1 },
        { x: -1, y: -1 },
        { x: -1, y: 1 }
      ]
    }
  },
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
};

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
    } else if (request.method === "expression/catalog") {
      queueMicrotask(() =>
        reply({ variables: {}, units: {}, types: {}, functions: [] })
      );
    } else if (request.method === "expression/setVariableDocument") {
      variableSource = request.params.source;
      queueMicrotask(() => reply({ diagnostics: [] }));
    } else if (request.method === "expression/analyzeGeometryHandles") {
      const parsed = parseGeometry(request.params.expression);
      if (!parsed) {
        queueMicrotask(() =>
          this.dispatchEvent(
            new MessageEvent("message", {
              data: JSON.stringify({
                jsonrpc: "2.0",
                id: request.id,
                error: { code: -32602, message: "Invalid pose" }
              })
            })
          )
        );
        return;
      }
      const handleId = crypto.randomUUID();
      geometrySources.set(handleId, request.params.expression);
      const finish = () =>
        reply({
          handleId,
          type: parsed.type,
          representation: "standard",
          canInsertVertex: false,
          components: Object.entries(parsed.values).map(([id, value]) => ({
            id,
            value,
            editable: !geometryLocked,
            reason: ""
          }))
        });
      if (holdGeometry) pendingGeometry.push(finish);
      else queueMicrotask(finish);
    } else if (request.method === "expression/editGeometryHandle") {
      const source = geometrySources.get(request.params.handleId);
      const parsed = source && parseGeometry(source);
      if (!parsed) throw new Error("Unknown geometry handle");
      const values: Record<string, number> = { ...parsed.values };
      for (const edit of request.params.edits) {
        if (edit.id === "x" || edit.id === "y" || edit.id === "heading") {
          values[edit.id] = edit.value;
        }
      }
      queueMicrotask(() =>
        reply({
          expression:
            parsed.type === "Pose"
              ? `Pose(${values.x} m, ${values.y} m, ${values.heading} rad)`
              : parsed.type === "Translation"
                ? `Translation(${values.x} m, ${values.y} m)`
                : `Rotation(${values.heading} rad)`
        })
      );
    } else if (request.method === "expression/analyze") {
      const time = /^([-\d.]+) s$/.exec(request.params.expression);
      const pose = /^Pose\(([-.\d]+) m, ([-.\d]+) m, ([-.\d]+) rad\)$/.exec(
        request.params.expression
      );
      const finish = () =>
        reply(
          pose
            ? {
                status: "valid",
                dependencies: [],
                preview: {
                  type: "Pose",
                  value: {
                    translation: { x: Number(pose[1]), y: Number(pose[2]) },
                    rotation: { radians: Number(pose[3]) }
                  }
                }
              }
            : time
              ? {
                  status: "valid",
                  dependencies: [],
                  preview: {
                    type: "Quantity",
                    value: Number(time[1]),
                    dimension: { second: 1 }
                  }
                }
              : {
                  status: "invalid",
                  dependencies: [],
                  diagnostic: { kind: "syntax", message: "Invalid expression" }
                }
        );
      if (heldAnalyses.has(request.params.expression)) {
        pendingAnalyses.push({
          source: request.params.expression,
          reply: finish
        });
      } else {
        queueMicrotask(finish);
      }
    } else if (request.method === "choreo/evaluateGeneration") {
      queueMicrotask(() =>
        reply({ config: robot, trajectory: request.params.trajectory })
      );
    } else if (request.method === "choreo/evaluateConfig") {
      if (checkMissingMass && variableSource.includes("// mass:")) {
        queueMicrotask(() =>
          this.dispatchEvent(
            new MessageEvent("message", {
              data: JSON.stringify({
                jsonrpc: "2.0",
                id: request.id,
                error: {
                  code: -32602,
                  message: "missing or invalid declaration: config.mass"
                }
              })
            })
          )
        );
      } else {
        queueMicrotask(() => reply(robot));
      }
    } else {
      throw new Error(`Unexpected expression request: ${request.method}`);
    }
  }
  close() {
    this.readyState = 3;
    this.dispatchEvent(new Event("close"));
  }
}

export function holdGeometryAnalysis() {
  holdGeometry = true;
}

export function lockGeometryComponents(locked: boolean) {
  geometryLocked = locked;
}

export function pendingGeometryCount() {
  return pendingGeometry.length;
}

export function releaseGeometryAnalysis() {
  holdGeometry = false;
  for (const finish of pendingGeometry.splice(0)) finish();
}

export function captureWorkspaceErrors() {
  capturedError = "";
  toast.error = (message) => {
    capturedError = String(message);
    return "workspace-error";
  };
}

export function workspaceError() {
  return capturedError;
}

export async function mountWorkspace(
  requested = false,
  codegenLanguage?: "Java" | "C++" | "Python",
  variablesSource = ""
) {
  if (requested) {
    const { newProject, newTrajectory } =
      await import("../src/document/ProjectDocumentStore");
    const project = newProject("Requested");
    if (codegenLanguage) {
      project.codegen = {
        root: "../generated",
        language: codegenLanguage,
        namespace: "frc.robot",
        genVars: true,
        genTrajData: true
      };
    }
    saved.set("Project.chor", project);
    saved.set("Requested.traj", newTrajectory("RequestedPath"));
    saved.set("variables.chex", variablesSource);
  }
  mockWindows("main");
  Object.assign(window.__TAURI_INTERNALS__, {
    plugins: { path: { sep: "\\", delimiter: ";" } }
  });
  mockIPC(
    (command, args) => {
      switch (command) {
        case "expression_service_url":
          return "ws://mock";
        case "plugin:app|version":
          return "2027.0.0-test";
        case "requested_file":
          requestedFileCount++;
          return requested
            ? { dir: "C:\\project", name: "Project.chor" }
            : null;
        case "plugin:dialog|save":
          return requestedFile;
        case "plugin:dialog|open":
          return (args?.options as { directory?: boolean } | undefined)
            ?.directory
            ? "C:\\project\\src\\main\\java\\frc\\robot"
            : requestedFile;
        case "plugin:dialog|ask":
          return true;
        case "plugin:path|dirname":
          return "C:\\project";
        case "plugin:path|basename":
          return "Project.chor";
        case "plugin:path|normalize":
          return String(args?.path);
        case "open_v4_diagnostic_file":
          diagnosticReport = structuredClone(args);
          return;
        case "open_in_explorer":
          return;
        case "get_deploy_root":
          return root;
        case "get_worker_count":
          return 2;
        case "set_deploy_root":
          root = String(args?.dir);
          return;
        case "create_variables":
          if (saved.has(String(args?.relativePath))) {
            throw new Error("Variables file already exists");
          }
          saved.set(String(args?.relativePath), args?.source);
          return;
        case "write_variables":
          saved.set(String(args?.relativePath), args?.source);
          return;
        case "write_v4_project": {
          const write = () => {
            if (failProjectWrites) {
              projectWriteFailures++;
              throw new Error("Project write failed");
            }
            saved.set(String(args?.fileName), structuredClone(args?.document));
          };
          if (projectWritesHeld) {
            return new Promise<void>((resolve, reject) =>
              pendingProjectWrites.push(() => {
                try {
                  write();
                  resolve();
                } catch (error) {
                  reject(error);
                }
              })
            );
          }
          write();
          return;
        }
        case "write_v4_trajectory":
          saved.set(String(args?.fileName), structuredClone(args?.document));
          return;
        case "render_v4_java": {
          const config = args?.config as {
            namespace: string;
            genVars: boolean;
            genTrajData: boolean;
          };
          return {
            files: {
              ...(config.genVars && {
                "ChoreoVars.java": `package ${config.namespace};`
              }),
              ...(config.genTrajData && {
                "ChoreoTraj.java": `package ${config.namespace};\npublic record ChoreoTraj() {}`
              })
            },
            warnings: []
          };
        }
        case "write_java_codegen": {
          if (typeof args?.files !== "object" || args.files === null) {
            throw new Error("Missing generated files");
          }
          const files = Object.entries(args.files);
          for (const [, content] of files) {
            if (typeof content !== "string")
              throw new Error("Invalid generated file");
          }
          const write = () => {
            for (const [name, content] of files) {
              if (typeof content !== "string")
                throw new Error("Invalid generated file");
              javaFiles.set(name, content);
            }
            javaWriteCount++;
          };
          if (javaWritesHeld) {
            return new Promise<void>((resolve) =>
              pendingJavaWrites.push(() => {
                write();
                resolve();
              })
            );
          }
          write();
          return;
        }
        case "rename_v4_trajectory": {
          const from = String(args?.from);
          const to = String(args?.to);
          if (!saved.has(from) || saved.has(to)) {
            throw new Error("Cannot rename trajectory");
          }
          saved.set(to, saved.get(from));
          saved.delete(from);
          return;
        }
        case "delete_v4_trajectory":
          if (failTrajectoryDeletes)
            throw new Error("Trajectory file is locked");
          saved.delete(String(args?.fileName));
          return;
        case "read_v4_project":
          return structuredClone(saved.get(String(args?.fileName)));
        case "read_all_v4_trajectories":
          return [...saved.entries()]
            .filter(([name]) => name.endsWith(".traj"))
            .map(([fileName, document]) => ({
              fileName,
              document: structuredClone(document)
            }));
        case "read_variables":
          return saved.get(String(args?.relativePath));
        case "cancel_all_v4_generators":
          return;
        case "cancel_v4_generator": {
          const handle = Number(args?.handle);
          const pending = pendingGenerators.get(handle);
          if (!pending) throw new Error("Generator is not running");
          cancelledGenerators.push(handle);
          pendingGenerators.delete(handle);
          pending.reject();
          return;
        }
        case "generate_v4": {
          const trajectory = structuredClone(args?.trajectory);
          if (typeof trajectory !== "object" || trajectory === null) {
            throw new Error("Missing trajectory");
          }
          const input = trajectory as {
            name: string;
            params: { waypoints: { pose: { val: unknown } }[] };
            config: unknown;
            snapshot: unknown;
            output: unknown;
          };
          generatedNames.push(input.name);
          const pose = input.params.waypoints[0].pose.val;
          const samples = Array.from({ length: 11 }, (_, index) => ({
            time: index / 10,
            pose,
            velocity: { vx: 0, vy: 0, omega: 0 },
            acceleration: { ax: 0, ay: 0, alpha: 0 }
          }));
          input.config = robot;
          input.snapshot = structuredClone(input.params);
          input.output = {
            sampleType: "Holonomic",
            waypoints: [0, 1],
            intervals: [10],
            splits: [0],
            trajectory: { samples }
          };
          if (!generatorsHeld) return input;
          const handle = Number(args?.handle);
          void emit(`v4-solver-ready-${handle}`);
          return new Promise((resolve, reject) => {
            pendingGenerators.set(handle, {
              resolve: () => resolve(input),
              reject: () => reject(new Error("Trajectory generation cancelled"))
            });
          });
        }
        default:
          throw new Error(`Unexpected Tauri command: ${command}`);
      }
    },
    { shouldMockEvents: true }
  );
  Reflect.set(window, "WebSocket", MockSocket);
  const { default: App } = await import("../src/App");
  createRoot(document.getElementById("root")!).render(<App />);
}

export function savedTrajectory() {
  return saved.get("NewPath.traj");
}

export function savedTrajectoryByName(name: string) {
  return saved.get(`${name}.traj`);
}

export function capturedDiagnosticReport() {
  return diagnosticReport;
}

export function checkConfigMass() {
  checkMissingMass = true;
}

export function savedVariables() {
  return saved.get("variables.chex");
}

export function savedTrajectoryNames() {
  return [...saved.keys()].filter((name) => name.endsWith(".traj"));
}

export function generatedJavaFile(name: string) {
  return javaFiles.get(name) ?? null;
}

export function generatedJavaWriteCount() {
  return javaWriteCount;
}

export function holdJavaWrites() {
  javaWritesHeld = true;
}

export function pendingJavaWriteCount() {
  return pendingJavaWrites.length;
}

export function releaseJavaWrites() {
  javaWritesHeld = false;
  for (const write of pendingJavaWrites.splice(0)) write();
}

export function requestedProjectCount() {
  return requestedFileCount;
}

export function setProjectWritesFail(value: boolean) {
  failProjectWrites = value;
}

export function projectWriteFailureCount() {
  return projectWriteFailures;
}

export function holdProjectWrites() {
  projectWritesHeld = true;
}

export function pendingProjectWriteCount() {
  return pendingProjectWrites.length;
}

export function releaseProjectWrites() {
  projectWritesHeld = false;
  for (const write of pendingProjectWrites.splice(0)) write();
}

export function setTrajectoryDeletesFail(value: boolean) {
  failTrajectoryDeletes = value;
}

export function generatedTrajectoryNames() {
  return generatedNames;
}

export function holdGenerators() {
  generatorsHeld = true;
}

export function cancelCount() {
  return cancelledGenerators.length;
}

export function finishGenerators() {
  for (const [handle, pending] of pendingGenerators) {
    pendingGenerators.delete(handle);
    pending.resolve();
  }
}

export function holdAnalysis(source: string) {
  heldAnalyses.add(source);
}

export function pendingAnalysisCount(source: string) {
  return pendingAnalyses.filter((pending) => pending.source === source).length;
}

export function releaseAnalysis(source: string) {
  heldAnalyses.delete(source);
  for (const pending of pendingAnalyses.splice(0)) {
    if (pending.source === source) pending.reply();
    else pendingAnalyses.push(pending);
  }
}
