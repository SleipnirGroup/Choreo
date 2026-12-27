import type { ProjectFile, TrajectoryFile } from "@choreo/document";

export type TrajectoryEntry = {
  fileName: string;
  document: TrajectoryFile;
};

export type DocumentContents = {
  project: ProjectFile;
  variablesSource: string;
  trajectories: TrajectoryEntry[];
};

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
