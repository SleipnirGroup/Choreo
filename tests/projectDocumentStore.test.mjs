import assert from "node:assert/strict";
import { test } from "node:test";
import { newProject, newTrajectory } from "../src/document/DocumentFiles.ts";
import { createDocument } from "./retainedDocumentTest.mjs";

function contents() {
  const project = newProject("Example");
  project.codegen = {
    root: "../generated",
    language: "C++",
    namespace: "robot",
    genVars: true,
    genTrajData: false
  };
  const trajectory = newTrajectory("Path");
  trajectory.params.waypoints.push({
    uuid: crypto.randomUUID(),
    pose: { exp: "unfinished(", val: null },
    intervals: 10,
    overrideIntervals: true,
    fixTranslation: true,
    fixHeading: true,
    split: false
  });
  return {
    project,
    variablesSource: "invalid draft",
    trajectories: [{ fileName: "Path.traj", document: trajectory }]
  };
}

test("keeps v4 drafts and unsupported settings through edits and undo", () => {
  const initial = contents();
  const store = createDocument(initial);
  const id = initial.trajectories[0].document.uuid;
  store.pathlist.paths.get(id).setName("Renamed");
  assert.equal(store.contents.trajectories[0].document.name, "Renamed");
  assert.deepEqual(store.contents.project.codegen, initial.project.codegen);
  assert.deepEqual(
    store.contents.trajectories[0].document.params.waypoints[0].pose,
    {
      exp: "unfinished(",
      val: null
    }
  );
  store.undo();
  assert.equal(store.contents.trajectories[0].document.name, "Path");
  store.redo();
  assert.equal(store.contents.trajectories[0].document.name, "Renamed");
});

test("revisions advance through edits, undo, redo and project replacement", () => {
  const store = createDocument(contents());
  const start = store.variablesRevision;
  store.setVariablesSource("next");
  const edited = store.variablesRevision;
  store.undo();
  const undone = store.variablesRevision;
  store.redo();
  assert.ok(edited > start);
  assert.ok(undone > edited);
  assert.ok(store.variablesRevision > undone);
  const session = store.sessionRevision;
  store.replace(contents());
  assert.ok(store.sessionRevision > session);
  assert.equal(store.history.canUndo, false);
});

test("updating a waypoint preview does not add an undo step", () => {
  const initial = contents();
  const path = initial.trajectories[0].document;
  const previous = {
    translation: { x: 1, y: 1 },
    rotation: { radians: 0 }
  };
  path.params.waypoints[0].pose.val = previous;
  const store = createDocument(initial);
  const point = store.pathlist.paths.get(path.uuid).params.waypoints[0];
  point.pose.setSource("Pose(2 m, 3 m, 0 rad)");
  const pose = { translation: { x: 2, y: 3 }, rotation: { radians: 0 } };
  point.cachePose("stale", pose);
  assert.deepEqual(point.pose.val, previous);
  point.cachePose("Pose(2 m, 3 m, 0 rad)", pose);
  assert.deepEqual(
    store.trajectories.get(path.uuid).document.params.waypoints[0].pose.val,
    pose
  );
  store.undo();
  assert.deepEqual(
    store.trajectories.get(path.uuid).document.params.waypoints[0].pose,
    { exp: "unfinished(", val: previous }
  );
});

test("rejects duplicate identities before replacing the current document", () => {
  const initial = contents();
  const store = createDocument(initial);
  const duplicate = contents();
  duplicate.trajectories.push(duplicate.trajectories[0]);
  assert.throws(() => store.replace(duplicate), /Duplicate trajectory UUID/);
  assert.equal(store.contents.project.uuid, initial.project.uuid);
  const uuid = initial.trajectories[0].document.uuid;
  assert.throws(
    () =>
      store.pathlist.paths
        .get(uuid)
        .deserializeFile(
          { ...initial.trajectories[0].document, uuid: crypto.randomUUID() },
          "Path.traj"
        ),
    /Cannot change a trajectory UUID/
  );
  assert.equal(store.contents.trajectories[0].document.uuid, uuid);
});

test("renames a trajectory as one undoable edit and rejects unsafe names", () => {
  const initial = contents();
  const store = createDocument(initial);
  const id = initial.trajectories[0].document.uuid;
  const other = newTrajectory("Other");
  store.pathlist.addFile("Other.traj", other);
  for (const invalid of [
    "",
    " bad",
    "bad.",
    "../bad",
    "CON",
    "con",
    "lpt1",
    "other"
  ]) {
    assert.ok(store.pathlist.validateName(invalid, id));
  }
  assert.equal(store.pathlist.validateName("COM0", id), undefined);
  store.pathlist.paths.get(id).setName("path");
  assert.equal(store.pathlist.paths.get(id).fileName, "path.traj");
  assert.equal(store.trajectories.get(id).document.name, "path");
  store.undo();
  assert.equal(store.pathlist.paths.get(id).fileName, "Path.traj");
  assert.equal(store.trajectories.get(id).document.name, "Path");
  assert.throws(
    () => store.pathlist.addFile("PATH.traj", newTrajectory("duplicate")),
    /Duplicate/
  );
});

test("deleting a waypoint repairs resolved constraints and retains marker anchors", () => {
  const initial = contents();
  const path = initial.trajectories[0].document;
  const first = path.params.waypoints[0];
  const middle = { ...structuredClone(first), uuid: crypto.randomUUID() };
  const last = { ...structuredClone(first), uuid: crypto.randomUUID() };
  const missing = crypto.randomUUID();
  path.params.waypoints.push(middle, last);
  path.params.constraints = [
    {
      uuid: crypto.randomUUID(),
      from: { uuid: middle.uuid },
      data: { type: "StopPoint" },
      enabled: true
    },
    {
      uuid: crypto.randomUUID(),
      from: { uuid: last.uuid },
      to: { uuid: middle.uuid },
      data: { type: "MaxLinearVelocity", max: { exp: "1 m/s", val: 1 } },
      enabled: true
    },
    {
      uuid: crypto.randomUUID(),
      from: { uuid: missing },
      to: { uuid: middle.uuid },
      data: { type: "MaxLinearVelocity", max: { exp: "invalid", val: null } },
      enabled: true
    }
  ];
  path.events = [
    {
      uuid: crypto.randomUUID(),
      name: "Marker",
      enabled: false,
      from: {
        target: { uuid: middle.uuid },
        targetTime: 2,
        offset: { exp: "0 s", val: 0 }
      }
    }
  ];
  const store = createDocument(initial);
  store.pathlist.paths.get(path.uuid).params.deleteWaypoint(middle.uuid);
  const result = store.contents.trajectories[0].document;
  assert.deepEqual(
    result.params.waypoints.map((waypoint) => waypoint.uuid),
    [first.uuid, last.uuid]
  );
  assert.equal(result.params.constraints.length, 2);
  assert.deepEqual(result.params.constraints[0].from, { uuid: last.uuid });
  assert.deepEqual(result.params.constraints[0].to, { uuid: first.uuid });
  assert.deepEqual(result.params.constraints[1].from, { uuid: missing });
  assert.deepEqual(result.params.constraints[1].to, { uuid: middle.uuid });
  assert.deepEqual(result.events[0].from.target, { uuid: middle.uuid });
  assert.equal(result.events[0].from.targetTime, 2);
  store.undo();
  assert.equal(
    store.contents.trajectories[0].document.params.waypoints.length,
    3
  );
});

test("duplicating remaps identities and references in current and generated data", () => {
  const initial = contents();
  const path = initial.trajectories[0].document;
  const waypoint = path.params.waypoints[0];
  const missing = crypto.randomUUID();
  path.params.constraints.push({
    uuid: crypto.randomUUID(),
    from: { uuid: waypoint.uuid },
    data: { type: "StopPoint" },
    enabled: true
  });
  path.snapshot = structuredClone(path.params);
  path.events = [
    {
      uuid: crypto.randomUUID(),
      name: "Marker",
      enabled: true,
      from: {
        target: { uuid: waypoint.uuid },
        targetTime: 1,
        offset: { exp: "0 s", val: 0 }
      }
    },
    {
      uuid: crypto.randomUUID(),
      name: "Unresolved",
      enabled: false,
      from: {
        target: { uuid: missing },
        targetTime: 2,
        offset: { exp: "invalid(", val: null }
      }
    }
  ];
  const store = createDocument(initial);
  store.pathlist.duplicatePath(path.uuid);
  const id = store.pathlist.activePathUUID;
  const copy = store.trajectories.get(id).document;
  assert.notEqual(copy.uuid, path.uuid);
  assert.notEqual(copy.params.waypoints[0].uuid, waypoint.uuid);
  assert.equal(copy.snapshot.waypoints[0].uuid, copy.params.waypoints[0].uuid);
  assert.notEqual(
    copy.params.constraints[2].uuid,
    path.params.constraints[2].uuid
  );
  assert.equal(
    copy.snapshot.constraints[2].uuid,
    copy.params.constraints[2].uuid
  );
  assert.deepEqual(copy.params.constraints[2].from, {
    uuid: copy.params.waypoints[0].uuid
  });
  assert.deepEqual(copy.events[0].from.target, {
    uuid: copy.params.waypoints[0].uuid
  });
  assert.notEqual(copy.events[0].uuid, path.events[0].uuid);
  assert.deepEqual(copy.events[1].from.target, { uuid: missing });
  assert.equal(copy.events[1].from.targetTime, 2);
  store.undo();
  assert.equal(store.pathlist.paths.has(id), false);
});
