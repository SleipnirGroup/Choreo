import { Commands } from "../src/document/tauriCommands";
import React from "react";
import { createRoot } from "react-dom/client";
import {
  createProjectDocument,
  newProject as newSchemaProject,
  newTrajectory
} from "../src/document/ProjectDocumentStore";
import { ExpressionProvider } from "../src/document/ExpressionContext";
import {
  ProjectSession,
  type FileCommands
} from "../src/document/ProjectSession";
import WaypointEditor from "../src/components/config/WaypointEditor";

let waypointDocument: ReturnType<typeof createProjectDocument>;
let waypointTrajectoryId: string;

export function mountWaypointEditor() {
  Commands.expressionServiceUrl = async () => {
    throw new Error("Expression service unavailable");
  };
  const trajectory = newTrajectory("Path");
  trajectory.params.waypoints = [0, 1].map((x) => ({
    uuid: crypto.randomUUID(),
    pose: {
      exp: `Pose(${x} m, 0 m, 0 rad)`,
      val: { translation: { x, y: 0 }, rotation: { radians: 0 } }
    },
    intervals: 10,
    overrideIntervals: true,
    fixTranslation: true,
    fixHeading: true,
    split: false
  }));
  waypointTrajectoryId = trajectory.uuid;
  waypointDocument = createProjectDocument({
    project: newSchemaProject("Project"),
    variablesSource: "",
    trajectories: [{ fileName: "Path.traj", document: trajectory }]
  });
  const container = document.createElement("div");
  document.body.appendChild(container);
  createRoot(container).render(
    React.createElement(
      ExpressionProvider,
      { document: waypointDocument },
      React.createElement(WaypointEditor, {
        document: waypointDocument,
        trajectoryId: trajectory.uuid,
        waypointId: trajectory.params.waypoints[0].uuid,
        onDraftChange: () => {}
      })
    )
  );
}

export function waypointEditorState() {
  return waypointDocument.trajectories.get(waypointTrajectoryId)!.document
    .params.waypoints[0];
}

export function exerciseWaypointIdentities() {
  const path = newTrajectory("Identity");
  path.params.waypoints = [0, 1].map((x) => ({
    uuid: crypto.randomUUID(),
    pose: {
      exp: `Pose(${x} m, 0 m, 0 rad)`,
      val: { translation: { x, y: 0 }, rotation: { radians: 0 } }
    },
    intervals: 10,
    overrideIntervals: true,
    fixTranslation: true,
    fixHeading: true,
    split: false
  }));
  const [first, second] = path.params.waypoints;
  const constraintUuid = crypto.randomUUID();
  const missing = crypto.randomUUID();
  path.params.constraints = [
    {
      uuid: constraintUuid,
      enabled: true,
      from: { uuid: second.uuid },
      data: { type: "StopPoint" }
    },
    {
      uuid: crypto.randomUUID(),
      enabled: true,
      from: { uuid: missing },
      data: { type: "StopPoint" }
    }
  ];
  path.events = [
    {
      uuid: crypto.randomUUID(),
      name: "Marker",
      enabled: true,
      from: {
        target: { uuid: first.uuid },
        targetTime: 4,
        offset: { exp: "0 s", val: 0 }
      }
    }
  ];
  const contents = {
    project: newSchemaProject("Project"),
    variablesSource: "",
    trajectories: [{ fileName: "Identity.traj", document: path }]
  };
  const original = createProjectDocument(contents);
  const before = original.contents.trajectories[0].document;
  const reopened = createProjectDocument(structuredClone(original.contents));
  const after = reopened.contents.trajectories[0].document;
  const copyId = reopened.duplicateTrajectory(path.uuid, "Copy", "Copy.traj");
  const duplicate = reopened.trajectories.get(copyId)!.document;
  return {
    before: {
      first: before.params.waypoints[0].uuid,
      second: before.params.waypoints[1].uuid,
      constraint: constraintUuid,
      missing,
      markerTarget: before.events[0].from.target
    },
    after: {
      first: after.params.waypoints[0].uuid,
      second: after.params.waypoints[1].uuid,
      constraint: after.params.constraints.find(
        (item) => item.uuid === constraintUuid
      ),
      missing: after.params.constraints.find(
        (item) => typeof item.from === "object" && item.from.uuid === missing
      ),
      markerTarget: after.events[0].from.target,
      markerTime: after.events[0].from.targetTime
    },
    duplicate: {
      first: duplicate.params.waypoints[0].uuid,
      second: duplicate.params.waypoints[1].uuid,
      constraint: duplicate.params.constraints.find(
        (item) =>
          typeof item.from === "object" &&
          item.from.uuid === duplicate.params.waypoints[1].uuid
      ),
      missing: duplicate.params.constraints.find(
        (item) => typeof item.from === "object" && item.from.uuid === missing
      ),
      markerTarget: duplicate.events[0].from.target
    }
  };
}

export async function exerciseFailedProjectSwitch() {
  const { document, session, commands } = await sessionFixture();
  const before = structuredClone(document.contents);
  let rootAttempted = false;
  commands.setDeployRoot = async () => {
    rootAttempted = true;
    throw new Error("unsaved files");
  };
  let rejected = false;
  try {
    await session.open({ root: "other", fileName: "Other.chor" });
  } catch {
    rejected = true;
  }
  commands.writeV4Trajectory = async () => {
    throw new Error("file is locked");
  };
  let saveAllRejected = false;
  try {
    await session.save();
  } catch {
    saveAllRejected = true;
  }
  return {
    rejected,
    rootAttempted,
    projectUnchanged: document.project.name === before.project.name,
    pathsUnchanged:
      JSON.stringify(document.contents.trajectories) ===
      JSON.stringify(before.trajectories),
    locationUnchanged: session.currentLocation?.root === "project",
    saveAllRejected
  };
}

export async function exerciseQueuedRootGuard(sameRoot = false) {
  let root = "";
  let release: (() => void) | undefined;
  const writes: string[] = [];
  Object.defineProperty(window, "__TAURI_INTERNALS__", {
    configurable: true,
    value: {
      invoke: async (command: string, args: Record<string, unknown>) => {
        if (command === "set_deploy_root") {
          root = String(args.dir);
        } else if (command === "get_deploy_root") {
          return root;
        } else if (command === "write_v4_trajectory") {
          writes.push(root);
          await new Promise<void>((resolve) => {
            release = resolve;
          });
        } else {
          throw new Error(`Unexpected command ${command}`);
        }
      }
    }
  });
  const trajectory = newTrajectory("RootGuard");
  await Commands.setDeployRoot("old");
  const first = Commands.writeV4Trajectory("RootGuard.traj", trajectory, "old");
  const deadline = Date.now() + 5000;
  while (release === undefined) {
    if (Date.now() > deadline) throw new Error("Timed out waiting for write");
    await new Promise((resolve) => setTimeout(resolve, 10));
  }
  const switchRoot = Commands.setDeployRoot(sameRoot ? "old" : "new");
  const stale = Commands.writeV4Trajectory(
    "RootGuard.traj",
    trajectory,
    "old"
  ).then(
    () => false,
    () => true
  );
  release();
  await Promise.all([first, switchRoot]);
  return { writes, root, staleRejected: await stale };
}

async function sessionFixture() {
  const project = newSchemaProject("Project");
  const trajectory = newTrajectory("Before");
  const document = createProjectDocument({
    project,
    variablesSource: "",
    trajectories: [{ fileName: "Before.traj", document: trajectory }]
  });
  let root = "";
  const calls: string[] = [];
  const commands: FileCommands = {
    getDeployRoot: async () => root,
    setDeployRoot: async (value) => {
      root = value;
      calls.push("root");
    },
    readV4Project: async () => project,
    readAllV4Trajectories: async () => [
      { fileName: "Before.traj", document: trajectory }
    ],
    readVariables: async () => "",
    createVariables: async () => {},
    writeV4Project: async () => {
      calls.push("project");
    },
    writeV4Trajectory: async (_name, value) => {
      calls.push(`trajectory:${value.name}`);
    },
    renameV4Trajectory: async () => {},
    deleteV4Trajectory: async () => {},
    writeVariables: async () => {
      calls.push("variables");
    },
    cancelAllV4: async () => {}
  };
  const session = new ProjectSession(document, commands);
  await session.open({ root: "project", fileName: "Project.chor" });
  calls.length = 0;
  return { document, session, commands, calls, uuid: trajectory.uuid };
}

export async function exerciseTransitionFlush() {
  const { document, session, calls, uuid } = await sessionFixture();
  document.renameTrajectory(uuid, "LatestEdit");
  await session.open({ root: "other", fileName: "Other.chor" });
  return calls;
}

export async function exerciseEditDuringTransition() {
  const { document, session, commands, uuid } = await sessionFixture();
  let release: (() => void) | undefined;
  commands.writeV4Trajectory = () =>
    new Promise((resolve) => {
      release = resolve;
    });
  let rootChanged = false;
  commands.setDeployRoot = async () => {
    rootChanged = true;
  };
  const transition = session
    .open({ root: "other", fileName: "Other.chor" })
    .then(
      () => false,
      () => true
    );
  const deadline = Date.now() + 5000;
  while (release === undefined) {
    if (Date.now() > deadline) throw new Error("Timed out waiting for write");
    await new Promise((resolve) => setTimeout(resolve, 10));
  }
  document.renameTrajectory(uuid, "DuringSave");
  release();
  return {
    rejected: await transition,
    rootChanged,
    editRetained:
      document.trajectories.get(uuid)?.document.name === "DuringSave"
  };
}

export async function exerciseEditDuringRootChange() {
  const { document, session, commands, uuid } = await sessionFixture();
  let release: (() => void) | undefined;
  const roots: string[] = [];
  commands.setDeployRoot = async (dir) => {
    roots.push(dir);
    if (dir === "other") {
      await new Promise<void>((resolve) => {
        release = resolve;
      });
    }
  };
  const transition = session
    .open({ root: "other", fileName: "Other.chor" })
    .then(
      () => false,
      () => true
    );
  const deadline = Date.now() + 5000;
  while (release === undefined) {
    if (Date.now() > deadline) throw new Error("Timed out waiting for root");
    await new Promise((resolve) => setTimeout(resolve, 10));
  }
  document.renameTrajectory(uuid, "DuringRootChange");
  release();
  return {
    rejected: await transition,
    roots,
    editRetained:
      document.trajectories.get(uuid)?.document.name === "DuringRootChange"
  };
}

export async function exerciseEditDuringOpen() {
  const { document, session, commands, uuid } = await sessionFixture();
  const project = structuredClone(document.project);
  let release: (() => void) | undefined;
  commands.readV4Project = () =>
    new Promise((resolve) => {
      release = () => resolve(project);
    });
  commands.readAllV4Trajectories = async () => [];
  const roots: string[] = [];
  commands.setDeployRoot = async (dir) => {
    roots.push(dir);
  };
  const transition = session
    .open({ fileName: "Other.chor", root: "other" })
    .then(
      () => false,
      () => true
    );
  const deadline = Date.now() + 5000;
  while (release === undefined) {
    if (Date.now() > deadline) throw new Error("Timed out waiting for read");
    await new Promise((resolve) => setTimeout(resolve, 10));
  }
  document.renameTrajectory(uuid, "DuringOpen");
  release();
  return {
    rejected: await transition,
    roots,
    editRetained:
      document.trajectories.get(uuid)?.document.name === "DuringOpen"
  };
}
