import { applySnapshot, onPatch, types, type Instance } from "mobx-state-tree";
import { UndoManager } from "mst-middlewares";
import type {
  ProjectFile,
  TrajectoryFile,
  WaypointID,
  WpiPose2D
} from "@choreo/document";

export type TrajectoryEntry = {
  fileName: string;
  document: TrajectoryFile;
};

export type DocumentContents = {
  project: ProjectFile;
  variablesSource: string;
  trajectories: TrajectoryEntry[];
};

function trajectoryFileName(name: string): string {
  if (
    !name ||
    name !== name.trim() ||
    name.endsWith(".") ||
    name.split("").some((character) => character.charCodeAt(0) <= 0x1f) ||
    /[<>:"/\\|?*]/.test(name) ||
    /^(con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$)/i.test(name)
  ) {
    throw new Error("Enter a valid path name.");
  }
  return `${name}.traj`;
}

function sameFileName(left: string, right: string): boolean {
  return left.toLowerCase() === right.toLowerCase();
}

export function anchorTime(trajectory: TrajectoryFile, target: WaypointID) {
  if (!trajectory.output || !trajectory.snapshot) return null;
  const points = trajectory.params.waypoints;
  const uuid =
    target === "first"
      ? points[0]?.uuid
      : target === "last"
        ? points.at(-1)?.uuid
        : target.uuid;
  const index = trajectory.snapshot.waypoints.findIndex(
    (point) => point.uuid === uuid
  );
  return index < 0 ? null : (trajectory.output.waypoints[index] ?? null);
}

export function newProject(name: string): ProjectFile {
  return {
    uuid: crypto.randomUUID(),
    name,
    version: 4,
    fieldId: "2026",
    variablesFile: "variables.chex",
    config: null,
    codegen: null
  };
}

export function newTrajectory(name: string): TrajectoryFile {
  return {
    uuid: crypto.randomUUID(),
    name,
    version: 4,
    config: null,
    snapshot: null,
    params: {
      waypoints: [],
      constraints: [
        {
          uuid: crypto.randomUUID(),
          from: "first",
          data: { type: "StopPoint" },
          enabled: true
        },
        {
          uuid: crypto.randomUUID(),
          from: "last",
          data: { type: "StopPoint" },
          enabled: true
        }
      ],
      targetDt: { exp: "0.05 s", val: 0.05 }
    },
    output: null,
    events: []
  };
}

function snapshot(contents: DocumentContents) {
  const trajectories: Record<string, TrajectoryEntry> = {};
  const names = new Set<string>();
  for (const entry of contents.trajectories) {
    if (Object.hasOwn(trajectories, entry.document.uuid)) {
      throw new Error(`Duplicate trajectory UUID: ${entry.document.uuid}`);
    }
    const name = entry.fileName.toLowerCase();
    if (names.has(name)) {
      throw new Error(`Duplicate trajectory filename: ${entry.fileName}`);
    }
    names.add(name);
    trajectories[entry.document.uuid] = entry;
  }
  return {
    project: contents.project,
    variablesSource: contents.variablesSource,
    trajectories
  };
}

function removeWaypoint(trajectory: TrajectoryFile, uuid: string) {
  const { waypoints } = trajectory.params;
  const deleted = waypoints.findIndex((waypoint) => waypoint.uuid === uuid);
  if (deleted < 0) throw new Error(`Unknown waypoint UUID: ${uuid}`);
  const indexOf = (id: WaypointID): number | undefined => {
    if (waypoints.length === 0) return undefined;
    if (id === "first") return 0;
    if (id === "last") return waypoints.length - 1;
    const index = waypoints.findIndex((waypoint) => waypoint.uuid === id.uuid);
    return index < 0 ? undefined : index;
  };
  const referencesDeleted = (id: WaypointID) =>
    typeof id === "object" && id.uuid === uuid;

  trajectory.params.constraints = trajectory.params.constraints.flatMap(
    (constraint) => {
      if (constraint.to === undefined) {
        return referencesDeleted(constraint.from) ? [] : [constraint];
      }
      const start = indexOf(constraint.from);
      const end = indexOf(constraint.to);
      if (start === undefined || end === undefined) return [constraint];
      if (
        start === deleted &&
        end === deleted &&
        (referencesDeleted(constraint.from) || referencesDeleted(constraint.to))
      ) {
        return [];
      }
      if (referencesDeleted(constraint.from)) {
        constraint.from = {
          uuid: waypoints[start + Math.sign(end - start)].uuid
        };
      }
      if (referencesDeleted(constraint.to)) {
        constraint.to = { uuid: waypoints[end + Math.sign(start - end)].uuid };
      }
      if (start > end) {
        [constraint.from, constraint.to] = [constraint.to, constraint.from];
      }
      return [constraint];
    }
  );
  waypoints.splice(deleted, 1);
}

const TrajectoryEntry = types.model("TrajectoryEntry", {
  fileName: types.string,
  document: types.frozen<TrajectoryFile>()
});

export const ProjectDocumentStore = types
  .model("ProjectDocumentStore", {
    project: types.frozen<ProjectFile>(),
    variablesSource: types.string,
    trajectories: types.map(TrajectoryEntry)
  })
  .volatile((self) => ({
    history: UndoManager.create({}, { targetStore: self }),
    revision: 0,
    variablesRevision: 0,
    sessionRevision: 0
  }))
  .views((self) => ({
    get contents(): DocumentContents {
      return {
        project: self.project,
        variablesSource: self.variablesSource,
        trajectories: Array.from(self.trajectories.values(), (entry) => ({
          fileName: entry.fileName,
          document: entry.document
        }))
      };
    }
  }))
  .actions((self) => ({
    afterCreate() {
      onPatch(self, (patch) => {
        self.revision++;
        if (patch.path === "/variablesSource") self.variablesRevision++;
      });
    },
    replace(contents: DocumentContents) {
      const next = snapshot(contents);
      self.history.withoutUndo(() => applySnapshot(self, next));
      self.history.clear();
      self.sessionRevision++;
    },
    setVariablesSource(source: string) {
      self.variablesSource = source;
    },
    editProject(edit: (draft: ProjectFile) => void) {
      const draft: ProjectFile = structuredClone(self.project);
      edit(draft);
      if (draft.uuid !== self.project.uuid) {
        throw new Error("Cannot change a project UUID");
      }
      self.project = draft;
    },
    addTrajectory(entry: TrajectoryEntry) {
      if (self.trajectories.has(entry.document.uuid)) {
        throw new Error(`Duplicate trajectory UUID: ${entry.document.uuid}`);
      }
      if (
        Array.from(self.trajectories.values()).some((existing) =>
          sameFileName(existing.fileName, entry.fileName)
        )
      ) {
        throw new Error(`Duplicate trajectory filename: ${entry.fileName}`);
      }
      self.trajectories.set(entry.document.uuid, entry);
    },
    renameTrajectory(uuid: string, name: string) {
      const entry = self.trajectories.get(uuid);
      if (!entry) throw new Error(`Unknown trajectory UUID: ${uuid}`);
      const fileName = trajectoryFileName(name);
      if (
        Array.from(self.trajectories.values()).some(
          (other) =>
            other.document.uuid !== uuid &&
            sameFileName(other.fileName, fileName)
        )
      ) {
        throw new Error(`A path named "${name}" already exists.`);
      }
      const draft = structuredClone(entry.document);
      draft.name = name;
      entry.fileName = fileName;
      entry.document = draft;
    },
    editTrajectory(uuid: string, edit: (draft: TrajectoryFile) => void) {
      const entry = self.trajectories.get(uuid);
      if (!entry) throw new Error(`Unknown trajectory UUID: ${uuid}`);
      const draft: TrajectoryFile = structuredClone(entry.document);
      edit(draft);
      if (draft.uuid !== uuid)
        throw new Error("Cannot change a trajectory UUID");
      const previous = entry.document.params.waypoints;
      const current = draft.params.waypoints;
      if (
        previous.length !== current.length ||
        previous.some((point, index) => point.uuid !== current[index].uuid)
      ) {
        for (const marker of draft.events) {
          const target = marker.from.target;
          if (
            typeof target === "object" &&
            !current.some((point) => point.uuid === target.uuid)
          ) {
            continue;
          }
          marker.from.targetTime = anchorTime(draft, target);
        }
      }
      entry.document = draft;
    },
    removeTrajectory(uuid: string) {
      if (!self.trajectories.delete(uuid)) {
        throw new Error(`Unknown trajectory UUID: ${uuid}`);
      }
    },
    undo() {
      if (self.history.canUndo) self.history.undo();
    },
    redo() {
      if (self.history.canRedo) self.history.redo();
    }
  }))
  .actions((self) => ({
    deleteWaypoint(trajectoryUuid: string, waypointUuid: string) {
      self.editTrajectory(trajectoryUuid, (draft) =>
        removeWaypoint(draft, waypointUuid)
      );
    },
    cacheWaypointPose(
      trajectoryUuid: string,
      waypointUuid: string,
      source: string,
      pose: WpiPose2D
    ) {
      const current = self.trajectories
        .get(trajectoryUuid)
        ?.document.params.waypoints.find(
          (waypoint) => waypoint.uuid === waypointUuid
        );
      if (!current || current.pose.exp !== source) return false;
      const previous = current.pose.val;
      if (
        previous?.translation.x === pose.translation.x &&
        previous.translation.y === pose.translation.y &&
        previous.rotation.radians === pose.rotation.radians
      ) {
        return true;
      }
      self.history.withoutUndo(() =>
        self.editTrajectory(trajectoryUuid, (draft) => {
          const waypoint = draft.params.waypoints.find(
            (item) => item.uuid === waypointUuid
          );
          if (!waypoint || waypoint.pose.exp !== source)
            throw new Error("Waypoint changed while updating its preview");
          waypoint.pose.val = pose;
        })
      );
      return true;
    },
    cacheMarkerOffset(
      trajectoryUuid: string,
      markerUuid: string,
      source: string,
      value: number
    ) {
      if (!Number.isFinite(value)) throw new Error("Invalid marker offset");
      const current = self.trajectories
        .get(trajectoryUuid)
        ?.document.events.find((marker) => marker.uuid === markerUuid);
      if (!current || current.from.offset.exp !== source) return false;
      if (current.from.offset.val === value) return true;
      self.history.withoutUndo(() =>
        self.editTrajectory(trajectoryUuid, (draft) => {
          const marker = draft.events.find((item) => item.uuid === markerUuid);
          if (!marker || marker.from.offset.exp !== source)
            throw new Error("Marker changed while updating its preview");
          marker.from.offset.val = value;
        })
      );
      return true;
    },
    duplicateTrajectory(uuid: string, name: string, fileName: string) {
      const source = self.trajectories.get(uuid);
      if (!source) throw new Error(`Unknown trajectory UUID: ${uuid}`);
      const copy: TrajectoryFile = structuredClone(source.document);
      copy.uuid = crypto.randomUUID();
      copy.name = name;
      const waypointIds = new Map<string, string>();
      const constraintIds = new Map<string, string>();
      const remap = (ids: Map<string, string>, id: string) => {
        let next = ids.get(id);
        if (next === undefined) {
          next = crypto.randomUUID();
          ids.set(id, next);
        }
        return next;
      };
      const parameters = copy.snapshot
        ? [copy.params, copy.snapshot]
        : [copy.params];
      for (const params of parameters) {
        for (const waypoint of params.waypoints) {
          waypoint.uuid = remap(waypointIds, waypoint.uuid);
        }
      }
      const reference = (id: WaypointID): WaypointID =>
        typeof id === "string"
          ? id
          : { uuid: waypointIds.get(id.uuid) ?? id.uuid };
      for (const params of parameters) {
        for (const constraint of params.constraints) {
          constraint.uuid = remap(constraintIds, constraint.uuid);
          constraint.from = reference(constraint.from);
          if (constraint.to !== undefined)
            constraint.to = reference(constraint.to);
        }
      }
      for (const marker of copy.events) {
        marker.uuid = crypto.randomUUID();
        marker.from.target = reference(marker.from.target);
      }
      self.addTrajectory({ fileName, document: copy });
      return copy.uuid;
    }
  }));

export function createProjectDocument(contents: DocumentContents) {
  const result = ProjectDocumentStore.create(snapshot(contents));
  result.history.clear();
  return result;
}

export type IProjectDocumentStore = Instance<typeof ProjectDocumentStore>;
