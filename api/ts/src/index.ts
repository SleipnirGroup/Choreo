import type {
  DifferentialTrajectorySample,
  ProjectDocument,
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
  projectDirectory: string | null;
  persistenceBlocked: boolean;
  persistenceError: ApiErrorPayload | null;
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

export type CodeGenLanguage = NonNullable<
  ProjectDocument["codegen"]
>["language"];

export interface CodeGenRequest {
  projectDirectory: string;
  obsoleteRoots: string[];
}

export interface CodeGenResponse {
  generated: true;
  language: CodeGenLanguage;
}

export interface RobotMetrics {
  tractionAcceleration: number;
  motorAcceleration: number;
  floorSpeed: number;
  floorAcceleration: number;
  angularSpeed: number;
  angularAcceleration: number;
}

export type JsonPatchOperation =
  | { op: "add" | "replace" | "test"; path: string; value: unknown }
  | { op: "remove"; path: string }
  | { op: "move" | "copy"; path: string; from: string };

export type JsonPatch = JsonPatchOperation[];
export type EventMarkerPatch = JsonPatch;
export type EventMarkerEdit = EventMarkerPatch;

export type PersistenceStatus =
  | { status: "pending" | "persisted"; error?: never }
  | { status: "failed"; error: ApiErrorPayload };

export interface MutationResult {
  requestId: string;
  revision: number;
  persistence: PersistenceStatus;
  resource?: {
    type: "project" | "trajectory" | "waypoint" | "constraint" | "event-marker";
    id: string;
  };
}

export interface VariablesDocument {
  source: string;
}

export interface NewSessionRequest {
  projectPath?: string;
  project: ProjectDocument;
  variables: VariablesDocument;
}

export interface VariablesDiagnostic {
  stage: "expression" | "config";
  severity: "error" | "warning";
  message: string;
  /** UTF-8 byte offsets, with an inclusive start and exclusive end. */
  range?: { start: number; end: number };
}

export interface VariablesDiagnostics {
  revision: number;
  configValidation: "valid" | "invalid" | "not_evaluated";
  diagnostics: VariablesDiagnostic[];
}

export interface SessionSnapshot {
  revision: number;
  project: ProjectDocument;
  trajectories: TrajectoryDocument[];
  variables: VariablesDocument | null;
}

export type SessionOperationEvent = {
  type: "session.operation";
  operationId: string;
  operation: "open" | "new" | "close" | "save" | "shutdown";
  message?: string;
  revision?: number;
} & (
  | {
      status:
        | "queued"
        | "running"
        | "succeeded"
        | "cancelled"
        | "needs_save_path";
      error?: ApiErrorPayload;
    }
  | { status: "failed"; error: ApiErrorPayload }
);

export type ServerEvent =
  | {
      type: "document.changed";
      projectId: string;
      revision: number;
      requestId?: string;
      operationId?: string;
    }
  | { type: "session.closed"; projectId: string; revision: number }
  | ({
      type: "session.persistence";
      projectId: string;
      revision: number;
    } & (
      | { success: true; error?: never }
      | { success: false; error: ApiErrorPayload }
    ))
  | SessionOperationEvent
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
