import assert from "node:assert/strict";
import { test } from "node:test";
import { newProject, newTrajectory } from "../src/document/DocumentFiles.ts";
import { ProjectSession } from "../src/document/ProjectSession.ts";
import { createDocument } from "./retainedDocumentTest.mjs";

function fixture() {
  const project = newProject("Initial");
  const trajectory = newTrajectory("Path");
  const initial = {
    project,
    variablesSource: "initial",
    trajectories: [{ fileName: "Path.traj", document: trajectory }]
  };
  let root = "";
  const saved = [];
  const nextProject = newProject("Opened");
  nextProject.variablesFile = "config.chex";
  const nextTrajectory = newTrajectory("Loaded");
  const commands = {
    getDeployRoot: async () => root,
    setDeployRoot: async (value) => {
      root = value;
    },
    cancelAllV4: async () => {},
    readV4Project: async () => nextProject,
    readAllV4Trajectories: async () => [
      { fileName: "Loaded.traj", document: nextTrajectory }
    ],
    readVariables: async (path) => {
      assert.equal(path, "config.chex");
      return "invalid draft(";
    },
    createVariables: async (name, value, expectedRoot) => {
      saved.push({ type: "createVariables", name, value, root: expectedRoot });
    },
    writeV4Project: async (name, value, expectedRoot) => {
      saved.push({ type: "project", name, value, root: expectedRoot });
    },
    writeV4Trajectory: async (name, value, expectedRoot) => {
      saved.push({ type: "trajectory", name, value, root: expectedRoot });
    },
    renameV4Trajectory: async (from, to, expectedRoot) => {
      saved.push({ type: "renameTrajectory", from, to, root: expectedRoot });
    },
    deleteV4Trajectory: async (name, expectedRoot) => {
      saved.push({ type: "deleteTrajectory", name, root: expectedRoot });
    },
    writeVariables: async (name, value, expectedRoot) => {
      saved.push({ type: "variables", name, value, root: expectedRoot });
    }
  };
  const document = createDocument(initial);
  return { document, commands, saved, root: () => root };
}

test("opens and saves exact v4 documents and standalone source", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  await session.open({ root: "project", fileName: "Name.with.dots.chor" });
  assert.equal(f.document.contents.variablesSource, "invalid draft(");
  assert.equal(f.document.contents.trajectories[0].fileName, "Loaded.traj");
  f.document.setVariablesSource("changed but invalid(");
  await session.save();
  assert.deepEqual(
    f.saved.map((entry) => [entry.type, entry.name, entry.root]),
    [
      ["project", "Name.with.dots.chor", "project"],
      ["variables", "config.chex", "project"],
      ["trajectory", "Loaded.traj", "project"]
    ]
  );
  assert.equal(f.saved[1].value, "changed but invalid(");
});

test("saves case-only renames and retries safely after a later write fails", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  await session.open({ root: "project", fileName: "project.chor" });
  const id = f.document.contents.trajectories[0].document.uuid;
  f.document.pathlist.paths.get(id).setName("loaded");
  const write = f.commands.writeV4Trajectory;
  f.commands.writeV4Trajectory = async () => {
    throw new Error("locked");
  };
  await assert.rejects(session.save(), /Could not save/);
  f.commands.writeV4Trajectory = write;
  await session.save();
  assert.deepEqual(
    f.saved.filter((entry) => entry.type === "renameTrajectory"),
    [
      {
        type: "renameTrajectory",
        from: "Loaded.traj",
        to: "loaded.traj",
        root: "project"
      }
    ]
  );
  assert.equal(
    f.saved.some((entry) => entry.type === "deleteTrajectory"),
    false
  );
  assert.ok(
    f.saved.some(
      (entry) => entry.type === "trajectory" && entry.name === "loaded.traj"
    )
  );
  f.document.undo();
  await session.save();
  assert.ok(
    f.saved.some(
      (entry) => entry.type === "renameTrajectory" && entry.to === "Loaded.traj"
    )
  );
});

test("tracks a case-only rename when the document changes during the rename", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  await session.open({ root: "project", fileName: "project.chor" });
  const id = f.document.contents.trajectories[0].document.uuid;
  f.document.pathlist.paths.get(id).setName("loaded");
  let release;
  f.commands.renameV4Trajectory = async (from, to) => {
    f.saved.push({ type: "renameTrajectory", from, to });
    await new Promise((resolve) => {
      release = resolve;
    });
  };
  const save = session.save();
  while (!release) await new Promise((resolve) => setTimeout(resolve, 0));
  f.document.undo();
  release();
  await assert.rejects(save, /changed while saving/);
  f.commands.renameV4Trajectory = async (from, to) => {
    f.saved.push({ type: "renameTrajectory", from, to });
  };
  await session.save();
  assert.deepEqual(
    f.saved.filter((entry) => entry.type === "renameTrajectory"),
    [
      { type: "renameTrajectory", from: "Loaded.traj", to: "loaded.traj" },
      { type: "renameTrajectory", from: "loaded.traj", to: "Loaded.traj" }
    ]
  );
});

test("failed open restores the previous root and document", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  await session.open({ root: "old", fileName: "old.chor" });
  const before = structuredClone(f.document.contents);
  f.commands.readVariables = async () => {
    throw new Error("locked");
  };
  await assert.rejects(
    session.open({ root: "new", fileName: "new.chor" }),
    /locked/
  );
  assert.equal(f.root(), "old");
  assert.deepEqual(f.document.contents, before);
  assert.deepEqual(session.currentLocation, {
    root: "old",
    fileName: "old.chor"
  });
});

test("does not switch projects when saving fails or the document changes", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  await session.open({ root: "old", fileName: "old.chor" });
  f.commands.writeVariables = async () => {
    throw new Error("locked");
  };
  await assert.rejects(
    session.open({ root: "new", fileName: "new.chor" }),
    /Could not save/
  );
  assert.equal(f.root(), "old");
  f.commands.writeVariables = async () => {};
  let release;
  f.commands.readVariables = () =>
    new Promise((resolve) => {
      release = resolve;
    });
  const pending = session.open({ root: "new", fileName: "new.chor" });
  while (!release) await new Promise((resolve) => setTimeout(resolve, 0));
  f.document.setVariablesSource("edit during open");
  release("opened");
  await assert.rejects(pending, /changed while opening/);
  assert.equal(f.root(), "old");
  assert.equal(f.document.variablesSource, "edit during open");
});

test("saves a new project with a separately created source file", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  f.document.setVariablesSource("unsaved draft");
  await assert.rejects(
    session.open({ root: "other", fileName: "other.chor" }),
    /unsaved project/
  );
  await session.saveAs({ root: "new", fileName: "New.chor" });
  assert.equal(f.saved[0].type, "createVariables");
  assert.equal(f.saved[0].value, "unsaved draft");
  assert.deepEqual(session.currentLocation, {
    root: "new",
    fileName: "New.chor"
  });
  assert.equal(f.root(), "new");
});

test("save-as preserves the existing source if creation fails", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  await session.open({ root: "old", fileName: "old.chor" });
  f.commands.createVariables = async () => {
    throw new Error("already exists");
  };
  await assert.rejects(
    session.saveAs({ root: "new", fileName: "new.chor" }),
    /already exists/
  );
  assert.equal(f.root(), "old");
  assert.deepEqual(session.currentLocation, {
    root: "old",
    fileName: "old.chor"
  });
});

test("starting a new project saves the old one and clears its location", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  await session.open({ root: "old", fileName: "old.chor" });
  f.document.setVariablesSource("old changes");
  assert.equal(session.isDirty, true);
  const contents = {
    project: newProject("New"),
    variablesSource: "new source",
    trajectories: []
  };
  await session.startNew(contents);
  assert.ok(
    f.saved.some(
      (entry) => entry.type === "variables" && entry.value === "old changes"
    )
  );
  assert.deepEqual(f.document.contents, contents);
  assert.equal(session.currentLocation, null);
  assert.equal(session.isDirty, false);
  assert.equal(f.document.history.canUndo, false);
});

test("starting a new project protects unsaved edits and failed saves", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  const contents = {
    project: newProject("New"),
    variablesSource: "",
    trajectories: []
  };
  f.document.setVariablesSource("unsaved changes");
  await assert.rejects(session.startNew(contents), /unsaved project/);
  assert.equal(f.document.variablesSource, "unsaved changes");
  await session.startNew(contents, true);
  await session.open({ root: "old", fileName: "old.chor" });
  f.document.setVariablesSource("existing changes");
  f.commands.writeVariables = async () => {
    throw new Error("locked");
  };
  await assert.rejects(session.startNew(contents), /Could not save/);
  assert.equal(f.document.variablesSource, "existing changes");
  assert.deepEqual(session.currentLocation, {
    root: "old",
    fileName: "old.chor"
  });
});

test("starting a new project rejects edits during generator cancellation", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  let release;
  f.commands.cancelAllV4 = () =>
    new Promise((resolve) => {
      release = resolve;
    });
  const pending = session.startNew({
    project: newProject("New"),
    variablesSource: "",
    trajectories: []
  });
  while (!release) await new Promise((resolve) => setTimeout(resolve, 0));
  f.document.setVariablesSource("edit during cancellation");
  release();
  await assert.rejects(pending, /changed while creating/);
  assert.equal(f.document.variablesSource, "edit during cancellation");
});

test("retries failed trajectory deletion before switching projects", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  await session.open({ root: "old", fileName: "old.chor" });
  const uuid = f.document.contents.trajectories[0].document.uuid;
  f.document.pathlist.deletePath(uuid);
  let attempts = 0;
  f.commands.deleteV4Trajectory = async (name, root) => {
    assert.equal(name, "Loaded.traj");
    assert.equal(root, "old");
    if (++attempts < 3) throw new Error("locked trajectory");
  };
  await assert.rejects(session.save(), /locked trajectory/);
  await assert.rejects(
    session.open({ root: "new", fileName: "new.chor" }),
    /locked trajectory/
  );
  assert.equal(f.root(), "old");
  await session.save();
  assert.equal(attempts, 3);
  await session.open({ root: "new", fileName: "new.chor" });
  assert.equal(attempts, 3);
});

test("recreates an undone deletion and does not delete paths in a new root", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  await session.open({ root: "old", fileName: "old.chor" });
  const uuid = f.document.contents.trajectories[0].document.uuid;
  f.document.pathlist.deletePath(uuid);
  await session.save();
  f.document.undo();
  await session.save();
  assert.ok(
    f.saved.some(
      (entry) =>
        entry.type === "deleteTrajectory" && entry.name === "Loaded.traj"
    )
  );
  assert.equal(f.saved.at(-1).type, "trajectory");
  f.document.pathlist.deletePath(uuid);
  await session.saveAs({ root: "new", fileName: "new.chor" });
  assert.equal(
    f.saved.filter(
      (entry) => entry.type === "deleteTrajectory" && entry.root === "new"
    ).length,
    0
  );
});

test("does not delete a trajectory if the document changes during writes", async () => {
  const f = fixture();
  const session = new ProjectSession(f.document, f.commands);
  await session.open({ root: "old", fileName: "old.chor" });
  const uuid = f.document.contents.trajectories[0].document.uuid;
  f.document.pathlist.deletePath(uuid);
  let release;
  f.commands.writeVariables = () =>
    new Promise((resolve) => {
      release = resolve;
    });
  const pending = session.save();
  while (!release) await new Promise((resolve) => setTimeout(resolve, 0));
  await assert.rejects(session.save(), /operation is in progress/);
  await assert.rejects(
    session.open({ root: "new", fileName: "new.chor" }),
    /operation is in progress/
  );
  f.document.undo();
  release();
  await assert.rejects(pending, /changed while saving/);
  assert.equal(
    f.saved.some((entry) => entry.type === "deleteTrajectory"),
    false
  );
});
