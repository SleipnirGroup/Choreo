import type {
  DifferentialTrajectorySample,
  ProjectDocument,
  ServerEventMarkerDocument,
  ServerTrajectorySample,
  TrajectoryDocument
} from "@choreo/document";

export interface ApiErrorPayload {
  code: string;
  message: string;
  requestId?: string;
  currentRevision?: number;
  details?: { path: string; message: string }[];
}

export interface SessionStatus {
  open: boolean;
  projectId: string | null;
  revision: number | null;
  dirty: boolean;
  hasProjectPath: boolean;
  projectDirectory?: string | null;
  persistenceBlocked: boolean;
  generations: GenerationJob[];
}

export interface GenerationJob {
  operationId: string;
  trajectoryId: string;
  status: "queued" | "running" | "cancelling";
  revision: number;
  progress: {
    message: string;
    data: unknown;
    samples?: (ServerTrajectorySample | DifferentialTrajectorySample)[];
  } | null;
}

export interface JavaCodegenRequest {
  projectDirectory: string;
  obsoleteRoots: string[];
}

export interface JavaCodegenResponse {
  generated: true;
}

export interface RobotMetrics {
  tractionAcceleration: number;
  motorAcceleration: number;
  floorSpeed: number;
  floorAcceleration: number;
  angularSpeed: number;
  angularAcceleration: number;
}

export type EventMarkerPatch = {
  name?: string;
  enabled?: boolean;
  from?: Partial<ServerEventMarkerDocument["from"]>;
};

export type EventMarkerEdit = EventMarkerPatch;

export interface VariablesDocument {
  source: string;
}

export interface SessionSnapshot {
  revision: number;
  project: ProjectDocument;
  trajectories: TrajectoryDocument[];
  variables: VariablesDocument;
}

export type ServerEvent =
  | { type: "document.changed"; projectId: string; revision: number }
  | { type: "session.closed"; projectId: string; revision: number }
  | {
      type: "session.persistence";
      projectId: string;
      revision: number;
      success: boolean;
      error?: ApiErrorPayload;
    }
  | {
      type: "session.operation";
      operationId: string;
      operation: string;
      status: string;
      message?: string;
      revision?: number;
      error?: ApiErrorPayload;
    }
  | {
      type: "generation.progress";
      operationId: string;
      trajectoryId: string;
      progress?: number;
      message?: string;
    }
  | {
      type: "generation.status";
      operationId: string;
      trajectoryId: string;
      status: string;
      message?: string;
      revision?: number;
    }
  | {
      type: "generation.finished";
      operationId: string;
      trajectoryId: string;
      status: string;
      revision?: number;
      error?: ApiErrorPayload;
    };

export interface ServerSessionState {
  status: SessionStatus | null;
  snapshot: SessionSnapshot | null;
  connected: boolean;
  loading: boolean;
  error: string | null;
  lastEvent: ServerEvent | null;
}
