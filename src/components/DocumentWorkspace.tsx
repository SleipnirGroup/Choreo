import { Fragment, useEffect, useRef, useState } from "react";
import { flushSync } from "react-dom";
import { observer } from "mobx-react";
import {
  DragDropContext,
  Draggable,
  Droppable,
  type DropResult
} from "@hello-pangea/dnd";
import { select, zoom, zoomIdentity, type ZoomBehavior } from "d3";
import { path, window as tauriWindow } from "@tauri-apps/api";
import { ask, open, save } from "@tauri-apps/plugin-dialog";
import hotkeys from "hotkeys-js";
import { toast } from "react-toastify";
import {
  Abc,
  Add,
  AspectRatio,
  CheckBoxOutlineBlankOutlined,
  CheckBoxOutlined,
  Clear,
  Close,
  ContentCopy,
  Delete,
  Edit,
  FilterCenterFocus,
  Flip,
  FolderOpen,
  Gradient,
  Grid4x4,
  KeyboardArrowRight,
  KeyboardDoubleArrowRight,
  Menu as MenuIcon,
  NearMe,
  OpenInNew,
  Pause,
  PlayArrow,
  Redo,
  Room,
  Route,
  RotateRight,
  Save,
  Search,
  ScatterPlot,
  Settings,
  ShapeLine,
  SquareOutlined,
  StopCircleOutlined,
  SyncOutlined,
  Undo,
  Visibility,
  WarningAmber
} from "@mui/icons-material";
import {
  Button,
  Checkbox,
  Divider,
  Drawer,
  FormControlLabel,
  IconButton,
  List,
  ListItemButton,
  ListItemText,
  Menu,
  MenuItem,
  Modal,
  Slider,
  Tab,
  Tabs,
  TextField,
  ToggleButton,
  ToggleButtonGroup,
  Tooltip
} from "@mui/material";
import {
  decodeProgressSamples,
  sameGenerationInputs
} from "@choreo/document-service";
import type {
  Constraint,
  Waypoint,
  WaypointID,
  WpiHolonomicSample
} from "@choreo/document";
import {
  anchorTime,
  createProjectDocument,
  newProject,
  newTrajectory,
  type DocumentContents
} from "../document/ProjectDocumentStore";
import { ProjectSession } from "../document/ProjectSession";
import {
  generateJavaFiles,
  validateJavaSettings
} from "../document/JavaCodegen";
import { DEFAULT_VARIABLES_SOURCE } from "../document/defaultVariables";
import {
  ExpressionProvider,
  useExpressions
} from "../document/ExpressionContext";
import { Commands } from "../document/tauriCommands";
import { sample } from "../util/MathUtil";
import { version } from "../util/version";
import LocalStorageKeys from "../util/LocalStorageKeys";
import { WaypointData } from "../document/WaypointData";
import Variable from "../assets/Variable";
import WaypointEditor, { useWaypointPreview } from "./config/WaypointEditor";
import RobotConfigSummary, {
  useRobotConfig
} from "./config/robotconfig/RobotConfigSummary";
import {
  ConstraintEditor,
  EventMarkerEditor,
  ExpressionField,
  useMarkerOffsetPreview
} from "./config/FeatureEditors";
import VariablesEditor from "./config/variables/VariablesEditor";
import KeyboardShortcutsPanel from "./config/KeyboardShortcutsPanel";
import { PathGradients } from "./config/robotconfig/PathGradient";
import viewStyles from "./config/WaypointConfigPanel.module.css";
import WaypointHandles from "./field/svg/WaypointHandles";
import ConstraintGeometry from "./field/svg/ConstraintGeometry";
import FieldAxisLines from "./field/svg/FieldAxisLines";
import FieldGrid from "./field/svg/FieldGrid";
import RobotPreview from "./field/svg/RobotPreview";
import Field2026 from "./field/svg/fields/FieldImage2026.svg";
import {
  allianceFlipTransform,
  fieldImageTransform,
  fieldViewBox
} from "./field/svg/fieldLayout";
import sidebarStyles from "./sidebar/Sidebar.module.css";
import ExpressionInputList from "./input/ExpressionInputList";
import fieldStyles from "./field/Field.module.css";
import navbarStyles from "./navbar/Navbar.module.css";

function freshDocument(): DocumentContents {
  const trajectory = newTrajectory("NewPath");
  return {
    project: newProject("Untitled"),
    variablesSource: DEFAULT_VARIABLES_SOURCE,
    trajectories: [{ fileName: "NewPath.traj", document: trajectory }]
  };
}

function errorText(error: unknown) {
  return error instanceof Error ? error.message : String(error);
}

type Props = {
  document: ReturnType<typeof createProjectDocument>;
  session: ProjectSession;
  requestedHandled: { current: boolean };
};

type WaypointTool = "pose" | "translation" | "empty" | "heading";
type PlacementTool = WaypointTool | Constraint["data"]["type"] | "event";
const waypointTools = [
  { value: "pose", ...WaypointData.FullWaypoint },
  { value: "translation", ...WaypointData.TranslationWaypoint },
  { value: "empty", ...WaypointData.EmptyWaypoint },
  { value: "heading", ...WaypointData.HeadingWaypoint }
] as const;
const constraintTools = [
  {
    value: "StopPoint",
    name: "Stop Point",
    shortName: "Stop",
    icon: <StopCircleOutlined />
  },
  {
    value: "MaxLinearVelocity",
    name: "Max Linear Velocity",
    shortName: "Max Velo",
    icon: <KeyboardArrowRight />
  },
  {
    value: "MaxLinearAcceleration",
    name: "Max Linear Acceleration",
    shortName: "Max Acc",
    icon: <KeyboardDoubleArrowRight />
  },
  {
    value: "MaxAngularVelocity",
    name: "Max Angular Velocity",
    shortName: "Max Ang Vel",
    icon: <SyncOutlined />
  },
  {
    value: "PointAt",
    name: "Point At",
    shortName: "Point At",
    icon: <NearMe />
  },
  {
    value: "Heading",
    name: "Heading",
    shortName: "Heading",
    icon: <RotateRight />
  }
] as const;

function waypointTool(point: Waypoint): (typeof waypointTools)[number] {
  return waypointTools[
    point.fixTranslation ? (point.fixHeading ? 0 : 1) : point.fixHeading ? 3 : 2
  ];
}

function scopeText(id: WaypointID, points: Waypoint[]): string {
  if (id === "first") return "Start";
  if (id === "last") return "End";
  const index = points.findIndex((point) => point.uuid === id.uuid);
  return index < 0 ? "!" : String(index + 1);
}

function constraintScope(constraint: Constraint, points: Waypoint[]): string {
  const from = scopeText(constraint.from, points);
  if (constraint.to === undefined) return from;
  const to = scopeText(constraint.to, points);
  if (constraint.from === "first" && constraint.to === "last") return "All";
  return from === to ? from : `${from}-${to}`;
}

const CodegenSettings = observer(function CodegenSettings({
  document,
  session
}: {
  document: Props["document"];
  session: ProjectSession;
}) {
  const initial = document.project.codegen;
  const [enabled, setEnabled] = useState(initial !== null);
  const [root, setRoot] = useState(initial?.root ?? "../generated");
  const [namespace, setNamespace] = useState(initial?.namespace ?? "");
  const [genVars, setGenVars] = useState(initial?.genVars ?? true);
  const [genTrajData, setGenTrajData] = useState(initial?.genTrajData ?? true);
  const [useChoreoLib, setUseChoreoLib] = useState(
    initial?.useChoreoLib ?? false
  );
  const [allowJava, setAllowJava] = useState(
    initial === null || initial.language === "Java"
  );
  const [error, setError] = useState("");

  function apply(settings: {
    enabled: boolean;
    root: string;
    namespace: string;
    genVars: boolean;
    genTrajData: boolean;
    useChoreoLib: boolean;
  }) {
    try {
      if (!settings.enabled) {
        document.editProject((draft) => {
          draft.codegen = null;
        });
      } else {
        const config = {
          root: settings.root,
          language: "Java" as const,
          ...(settings.namespace ? { namespace: settings.namespace } : {}),
          genVars: settings.genVars,
          genTrajData: settings.genTrajData,
          useChoreoLib: settings.useChoreoLib
        };
        validateJavaSettings(config);
        document.editProject((draft) => {
          draft.codegen = config;
        });
      }
      setError("");
    } catch (failure) {
      setError(errorText(failure));
    }
  }

  const values = {
    enabled,
    root,
    namespace,
    genVars,
    genTrajData,
    useChoreoLib
  };

  async function chooseFolder() {
    const location = session.currentLocation;
    if (!location)
      throw new Error("Save the project before choosing an output folder.");
    const revision = document.revision;
    const sessionRevision = document.sessionRevision;
    const selected = await open({
      title: "Choose Folder for Generated Files",
      directory: true,
      multiple: false
    });
    if (selected === null) return;
    if (
      session.currentLocation?.root !== location.root ||
      session.currentLocation?.fileName !== location.fileName ||
      document.sessionRevision !== sessionRevision ||
      document.revision !== revision
    ) {
      throw new Error("The project changed while choosing the output folder.");
    }
    const separator = path.sep();
    const fromPath = await path.normalize(location.root);
    const toPath = await path.normalize(selected);
    if (
      session.currentLocation?.root !== location.root ||
      session.currentLocation?.fileName !== location.fileName ||
      document.sessionRevision !== sessionRevision ||
      document.revision !== revision
    ) {
      throw new Error("The project changed while choosing the output folder.");
    }
    const from = fromPath.split(/[\\/]+/);
    const to = toPath.split(/[\\/]+/);
    const windows = separator === "\\";
    const equals = (a: string, b: string) =>
      windows ? a.toLowerCase() === b.toLowerCase() : a === b;
    const volume = (value: string) => {
      const unc = /^(?:\\\\|\/\/)([^\\/]+)[\\/]([^\\/]+)/.exec(value);
      return unc
        ? `${unc[1]}\\${unc[2]}`
        : (value.match(/^[a-zA-Z]:/)?.[0] ?? "");
    };
    if (
      (windows &&
        (!volume(fromPath) || !equals(volume(fromPath), volume(toPath)))) ||
      (!windows && (!fromPath.startsWith("/") || !toPath.startsWith("/")))
    ) {
      throw new Error("Choose a folder on the same drive as the project.");
    }
    let common = 0;
    while (
      common < from.length &&
      common < to.length &&
      equals(from[common], to[common])
    )
      common++;
    const relative =
      [...from.slice(common).map(() => ".."), ...to.slice(common)].join(
        separator
      ) || ".";
    setRoot(relative);
    apply({ ...values, root: relative, enabled: true });
    setEnabled(true);
  }

  return (
    <section
      aria-label="Code generation settings"
      style={{ margin: 8, maxWidth: 900 }}
    >
      <Divider sx={{ color: "gray", marginBlock: 2 }}>
        JAVA CODE GENERATION
      </Divider>
      <p>
        Choreo can generate Java files to keep robot code consistent with your
        trajectories. Choose the output folder for generated files.
      </p>
      {initial && initial.language !== "Java" && !allowJava && (
        <div role="alert">
          {initial.language} generation is unsupported. Existing settings are
          preserved until you explicitly switch to Java.
          <Button
            onClick={() => {
              setAllowJava(true);
              apply(values);
            }}
          >
            Switch to Java code generation
          </Button>
        </div>
      )}
      <fieldset
        disabled={!allowJava}
        style={{ border: 0, padding: 0, margin: 0 }}
      >
        <FormControlLabel
          control={
            <Checkbox
              checked={enabled}
              onChange={(event) => {
                const next = event.target.checked;
                setEnabled(next);
                apply({ ...values, enabled: next });
              }}
            />
          }
          label="Enable Java code generation"
        />
        {enabled && (
          <div style={{ display: "grid", gap: 12 }}>
            <TextField
              label="Output root relative to project"
              value={root}
              onChange={(event) => setRoot(event.target.value)}
              onBlur={() => apply(values)}
            />
            <Button
              variant="contained"
              startIcon={<FolderOpen />}
              onClick={() =>
                void chooseFolder().catch((failure: unknown) =>
                  setError(errorText(failure))
                )
              }
            >
              {initial
                ? "Change Folder for Generated Files"
                : "Choose Folder for Generated Files"}
            </Button>
            <TextField
              label="Java package (optional if inferred)"
              value={namespace}
              onChange={(event) => setNamespace(event.target.value)}
              onBlur={() => apply(values)}
            />
            <FormControlLabel
              control={
                <Checkbox
                  checked={genVars}
                  onChange={(event) => {
                    setGenVars(event.target.checked);
                    apply({ ...values, genVars: event.target.checked });
                  }}
                />
              }
              label="Generate variables"
            />
            <FormControlLabel
              control={
                <Checkbox
                  checked={genTrajData}
                  onChange={(event) => {
                    setGenTrajData(event.target.checked);
                    apply({ ...values, genTrajData: event.target.checked });
                  }}
                />
              }
              label="Generate trajectory metadata"
            />
            <FormControlLabel
              control={
                <Checkbox
                  checked={useChoreoLib}
                  onChange={(event) => {
                    setUseChoreoLib(event.target.checked);
                    apply({ ...values, useChoreoLib: event.target.checked });
                  }}
                />
              }
              label="Include ChoreoLib helpers"
            />
          </div>
        )}
        {!enabled && (
          <Button
            variant="contained"
            startIcon={<FolderOpen />}
            onClick={() =>
              void chooseFolder().catch((failure: unknown) =>
                setError(errorText(failure))
              )
            }
          >
            Choose Folder for Generated Files
          </Button>
        )}
      </fieldset>
      <p>
        We recommend excluding <code>**/ChoreoVars.java</code> and{" "}
        <code>**/ChoreoTraj.java</code> from code formatting.
      </p>
      <div role={error ? "alert" : undefined} style={{ minHeight: 24 }}>
        {error}
      </div>
    </section>
  );
});

const WaypointPreview = observer(function WaypointPreview({
  document,
  trajectoryId,
  waypointId,
  label
}: {
  document: Props["document"];
  trajectoryId: string;
  waypointId: string;
  label: string;
}) {
  const error = useWaypointPreview({ document, trajectoryId, waypointId });
  return error ? (
    <div role="alert">
      {label}: {error}
    </div>
  ) : null;
});

const MarkerPreview = observer(function MarkerPreview({
  document,
  trajectoryId,
  markerId,
  label
}: {
  document: Props["document"];
  trajectoryId: string;
  markerId: string;
  label: string;
}) {
  const error = useMarkerOffsetPreview({ document, trajectoryId, markerId });
  return error ? (
    <div role="alert">
      {label}: {error}
    </div>
  ) : null;
});

const TrajectoryFreshness = observer(function TrajectoryFreshness({
  document,
  trajectoryId
}: {
  document: Props["document"];
  trajectoryId: string;
}) {
  const expression = useExpressions();
  const trajectory = document.trajectories.get(trajectoryId)?.document;
  const sessionRevision = document.sessionRevision;
  const variablesRevision = document.variablesRevision;
  const [result, setResult] = useState<{
    trajectory: NonNullable<typeof trajectory>;
    sessionRevision: number;
    variablesRevision: number;
    status: string;
  }>();
  useEffect(() => {
    if (
      !trajectory?.output ||
      !trajectory.snapshot ||
      !trajectory.config ||
      !expression.documentClient ||
      !expression.published
    ) {
      return;
    }
    const abort = new AbortController();
    const stored = structuredClone(trajectory);
    const snapshot = stored.snapshot;
    const config = stored.config;
    if (!snapshot || !config) return;
    void expression.documentClient.evaluateMotion(stored, abort.signal).then(
      (current) => {
        if (abort.signal.aborted) return;
        const fresh = sameGenerationInputs(
          { config, trajectory: { ...stored, params: snapshot } },
          current
        );
        setResult({
          trajectory,
          sessionRevision,
          variablesRevision,
          status: fresh ? "up to date" : "outdated"
        });
      },
      (error: unknown) => {
        if (abort.signal.aborted) return;
        setResult({
          trajectory,
          sessionRevision,
          variablesRevision,
          status: `freshness unavailable: ${errorText(error)}`
        });
      }
    );
    return () => abort.abort();
  }, [
    expression.documentClient,
    expression.published,
    sessionRevision,
    trajectory,
    variablesRevision
  ]);
  if (!trajectory?.output) return null;
  const status =
    expression.published &&
    result?.trajectory === trajectory &&
    result.sessionRevision === sessionRevision &&
    result.variablesRevision === variablesRevision
      ? result.status
      : "freshness unknown";
  return (
    <div
      role="status"
      style={{
        position: "absolute",
        bottom: 20,
        left: 16,
        background: "var(--background-light-gray)",
        padding: 8,
        borderRadius: 6
      }}
    >
      Stored trajectory ({status})
    </div>
  );
});

const Workspace = observer(function Workspace({
  document,
  session,
  requestedHandled
}: Props) {
  const expression = useExpressions();
  const { config: robotConfig, error: robotConfigError } =
    useRobotConfig(document);
  const [activeId, setActiveId] = useState(
    () => document.contents.trajectories[0]?.document.uuid
  );
  const [selectedId, setSelectedId] = useState<string>();
  const [constraintId, setConstraintId] = useState<string>();
  const [constraintDraft, setConstraintDraft] = useState<{
    id: string;
    target?: string;
    heading?: string;
  }>();
  const [markerId, setMarkerId] = useState<string>();
  const [tool, setTool] = useState<PlacementTool | null>("pose");
  const [draft, setDraft] = useState("");
  const [menuOpen, setMenuOpen] = useState(false);
  const [settingsOpen, setSettingsOpen] = useState(false);
  const [settingsTab, setSettingsTab] = useState(0);
  const [variablesOpen, setVariablesOpen] = useState(false);
  const [renameTarget, setRenameTarget] = useState<{
    uuid: string;
    sessionRevision: number;
    originalName: string;
  }>();
  const [renameDraft, setRenameDraft] = useState("");
  const [playing, setPlaying] = useState(false);
  const [animationTime, setAnimationTime] = useState(0);
  const [saveTime, setSaveTime] = useState<Date>();
  const [expandedPaths, setExpandedPaths] = useState<string[]>([]);
  const [pathSearch, setPathSearch] = useState("");
  const [pathSearchRegex, setPathSearchRegex] = useState(false);
  const [sortPaths, setSortPaths] = useState(false);
  const resizingSidebar = useRef(false);
  const [hoveredWaypoint, setHoveredWaypoint] = useState<string>();
  const [hoveredConstraint, setHoveredConstraint] = useState<string>();
  const [visibleRanges, setVisibleRanges] = useState<
    Record<string, [number, number]>
  >({});
  const [fieldMenu, setFieldMenu] = useState<{
    x: number;
    y: number;
    fieldX: number;
    fieldY: number;
    trajectoryId: string;
    sessionRevision: number;
    waypointId?: string;
  }>();
  const [layersOpen, setLayersOpen] = useState(false);
  const [gradientAnchor, setGradientAnchor] = useState<HTMLElement | null>(
    null
  );
  const [gradient, setGradient] = useState<keyof typeof PathGradients>("None");
  const [layers, setLayers] = useState(() => ({
    field: true,
    grid: false,
    trajectory: true,
    samples: false,
    waypoints: true,
    focus: false,
    flipped:
      localStorage.getItem(LocalStorageKeys.FLIPPED_TRAJECTORY) === "true"
  }));
  const [fieldView, setFieldView] = useState({ x: 0, y: 0, scale: 1 });
  const [saveState, setSaveState] = useState<
    "saved" | "saving" | "error" | "no-location"
  >(() => (session.currentLocation ? "saved" : "no-location"));
  const [saveEpoch, setSaveEpoch] = useState(0);
  const [codegenAttempt, setCodegenAttempt] = useState(0);
  const [codegenStatus, setCodegenStatus] = useState<{
    session: number;
    revision: number;
    message: string;
    warning: boolean;
  }>();
  const [running, setRunning] = useState<Record<string, boolean>>({});
  const [bulkRunning, setBulkRunning] = useState(false);
  const bulkAbort = useRef<AbortController | null>(null);
  const bulkActive = useRef(new Set<string>());
  const [progress, setProgress] = useState<
    Record<string, WpiHolonomicSample[]>
  >({});
  const queue = useRef<Promise<void>>(Promise.resolve());
  const frame = useRef<SVGGElement | null>(null);
  const field = useRef<SVGSVGElement | null>(null);
  const fieldZoom = useRef<ZoomBehavior<SVGSVGElement, unknown> | null>(null);
  const waypointDrag = useRef<
    | {
        trajectoryId: string;
        sessionRevision: number;
        order: string[];
      }
    | undefined
  >(undefined);
  const revision = document.revision;
  const sessionRevision = document.sessionRevision;
  const entry = activeId ? document.trajectories.get(activeId) : undefined;
  const trajectory = entry?.document;
  const query = pathSearch.trim();
  let searchPattern: RegExp | undefined;
  let searchError: string | undefined;
  if (pathSearchRegex && query) {
    try {
      searchPattern = new RegExp(pathSearch, "i");
    } catch (error) {
      if (!(error instanceof SyntaxError)) throw error;
      searchError = "Invalid regular expression";
    }
  }
  const visiblePaths = document.contents.trajectories.filter((item) => {
    if (!query) return true;
    return searchPattern
      ? searchPattern.test(item.document.name)
      : item.document.name.toLowerCase().includes(query.toLowerCase());
  });
  if (sortPaths) {
    visiblePaths.sort((a, b) => a.document.name.localeCompare(b.document.name));
  }
  const selected = trajectory?.params.waypoints.find(
    (point) => point.uuid === selectedId
  );
  const storedSamples = trajectory?.output?.trajectory.samples ?? [];
  const duration = storedSamples.at(-1)?.time ?? 0;
  const animatedPose = sample(animationTime, storedSamples);
  const playbackMarkers =
    trajectory?.events.flatMap((marker) => {
      const { targetTime, offset } = marker.from;
      if (!marker.enabled || targetTime == null || offset.val == null)
        return [];
      const time = targetTime + offset.val;
      if (!Number.isFinite(time) || time < 0 || time > duration) return [];
      const pose = sample(time, storedSamples);
      return pose ? [{ marker, time, pose }] : [];
    }) ?? [];
  const playback = useRef({ playing, animationTime });
  playback.current = { playing, animationTime };
  const keyboardSelection = useRef({
    activeId,
    selectedId,
    draft,
    client: expression.client,
    published: expression.published
  });
  keyboardSelection.current = {
    activeId,
    selectedId,
    draft,
    client: expression.client,
    published: expression.published
  };
  const keyboardEdits = useRef<Promise<void>>(Promise.resolve());

  useEffect(() => () => bulkAbort.current?.abort(), []);

  function enqueue<T>(operation: () => Promise<T>): Promise<T> {
    const result = queue.current.then(operation);
    queue.current = result.then(
      () => undefined,
      () => undefined
    );
    return result;
  }

  function report(error: unknown) {
    setSaveState("error");
    toast.error(errorText(error));
  }

  async function saveCurrent() {
    if (!session.currentLocation) return false;
    setSaveState("saving");
    await session.save();
    setSaveState("saved");
    setSaveTime(new Date());
    setSaveEpoch((value) => value + 1);
    return true;
  }

  async function saveAs() {
    const file = await save({
      title: "Save Document",
      filters: [{ name: "Choreo Document", extensions: ["chor"] }]
    });
    if (file === null) return false;
    const location = {
      root: await path.dirname(file),
      fileName: await path.basename(file)
    };
    setSaveState("saving");
    await session.saveAs(location);
    setSaveState("saved");
    setSaveTime(new Date());
    setSaveEpoch((value) => value + 1);
    return true;
  }

  async function prepareUnsaved() {
    if (session.currentLocation || !session.isDirty) return true;
    if (
      await ask("Save the current project first?", {
        title: "Choreo",
        kind: "warning"
      })
    ) {
      return saveAs();
    }
    return ask("Discard changes to the unsaved project?", {
      title: "Choreo",
      kind: "warning"
    });
  }

  async function openProject() {
    const file = await open({
      title: "Open a .chor file",
      multiple: false,
      filters: [{ name: "Choreo Document", extensions: ["chor"] }]
    });
    if (file === null || !(await prepareUnsaved())) return;
    bulkAbort.current?.abort();
    await expression.generator?.cancelAll();
    await session.open(
      { root: await path.dirname(file), fileName: await path.basename(file) },
      true
    );
    setSaveState("saved");
    setSaveTime(undefined);
    setSaveEpoch((value) => value + 1);
    setMenuOpen(false);
  }

  async function createProject() {
    if (!(await prepareUnsaved())) return;
    bulkAbort.current?.abort();
    await expression.generator?.cancelAll();
    await session.startNew(freshDocument(), true);
    setSaveState("no-location");
    setSaveTime(undefined);
    setMenuOpen(false);
  }

  useEffect(() => {
    if (requestedHandled.current) return;
    requestedHandled.current = true;
    let active = true;
    const initialRevision = document.revision;
    void enqueue(async () => {
      const requested = await Commands.requestedProject();
      if (!active || !requested) return;
      if (session.currentLocation || document.revision !== initialRevision) {
        throw new Error(
          "The project changed before the requested file could be opened."
        );
      }
      await session.open({ root: requested.dir, fileName: requested.name });
      if (active) {
        setSaveState("saved");
        setSaveTime(undefined);
        setSaveEpoch((value) => value + 1);
      }
    }).catch((error: unknown) => {
      if (active) report(error);
    });
    return () => {
      active = false;
    };
  }, [document, requestedHandled, session]);

  useEffect(() => {
    const config = document.project.codegen;
    const location = session.currentLocation;
    if (!config || !location || session.isDirty || saveState !== "saved")
      return;
    const sessionId = document.sessionRevision;
    const savedRevision = document.revision;
    if (config.language !== "Java") {
      setCodegenStatus({
        session: sessionId,
        revision: savedRevision,
        warning: true,
        message: `${config.language} code generation is not supported. Previous generated files are not updated.`
      });
      return;
    }
    const abort = new AbortController();
    const saved = structuredClone(document.contents);
    const ensureCurrent = () => {
      abort.signal.throwIfAborted();
      if (
        document.sessionRevision !== sessionId ||
        document.revision !== savedRevision ||
        session.isDirty ||
        session.currentLocation?.root !== location.root
      ) {
        throw new Error("Project changed while generating Java.");
      }
    };
    void (async () => {
      const warnings: string[] = [];
      validateJavaSettings(config);
      let generateVariables = config.genVars;
      if (generateVariables) {
        if (!expression.published || !expression.documentClient) {
          generateVariables = false;
          warnings.push(
            "Variables are invalid or unavailable; previous ChoreoVars.java is stale."
          );
        } else {
          try {
            await expression.documentClient.evaluateConfig(abort.signal);
            ensureCurrent();
          } catch (error) {
            ensureCurrent();
            generateVariables = false;
            warnings.push(
              `Robot configuration is invalid; previous ChoreoVars.java is stale: ${errorText(error)}`
            );
          }
        }
      }
      const paths = [];
      if (config.genTrajData) {
        for (const { document: trajectory } of saved.trajectories) {
          let fresh: boolean | null = null;
          if (
            trajectory.output &&
            trajectory.snapshot &&
            trajectory.config &&
            expression.published &&
            expression.documentClient
          ) {
            try {
              const evaluated = await expression.documentClient.evaluateMotion(
                trajectory,
                abort.signal
              );
              ensureCurrent();
              fresh = sameGenerationInputs(
                {
                  config: trajectory.config,
                  trajectory: { ...trajectory, params: trajectory.snapshot }
                },
                evaluated
              );
            } catch (error) {
              ensureCurrent();
              warnings.push(
                `${trajectory.name}: freshness unavailable: ${errorText(error)}`
              );
            }
          }
          paths.push({ document: trajectory, fresh });
        }
      }
      const files: Record<string, string> = {};
      for (const kind of ["variables", "trajectories"] as const) {
        if (
          (kind === "variables" && !generateVariables) ||
          (kind === "trajectories" && !config.genTrajData)
        ) {
          continue;
        }
        try {
          const result = await generateJavaFiles(
            {
              ...config,
              genVars: kind === "variables",
              genTrajData: kind === "trajectories"
            },
            saved.variablesSource,
            paths,
            expression.client,
            abort.signal,
            ensureCurrent
          );
          Object.assign(files, result.files);
          warnings.push(...result.warnings);
        } catch (error) {
          ensureCurrent();
          warnings.push(
            `Java ${kind} were not updated; previous output may be stale: ${errorText(error)}`
          );
        }
      }
      ensureCurrent();
      await enqueue(async () => {
        ensureCurrent();
        await Commands.writeJavaCodegen(config.root, files, location.root);
      });
      ensureCurrent();
      setCodegenStatus({
        session: sessionId,
        revision: savedRevision,
        warning: warnings.length > 0,
        message: warnings.length
          ? warnings.join("\n")
          : "Java code generation is up to date."
      });
    })().catch((error: unknown) => {
      if (!abort.signal.aborted) {
        setCodegenStatus({
          session: sessionId,
          revision: savedRevision,
          warning: true,
          message: `Java code generation failed; previous files may be stale: ${errorText(error)}`
        });
      }
    });
    return () => abort.abort();
  }, [
    codegenAttempt,
    document,
    expression.client,
    expression.documentClient,
    expression.published,
    revision,
    saveEpoch,
    saveState,
    session,
    sessionRevision
  ]);

  useEffect(() => {
    const first = document.contents.trajectories[0]?.document.uuid;
    setActiveId(first);
    setSelectedId(undefined);
    setConstraintId(undefined);
    setMarkerId(undefined);
  }, [document, sessionRevision]);

  useEffect(() => setConstraintDraft(undefined), [activeId, constraintId]);

  useEffect(() => {
    setDraft(selected?.pose.exp ?? "");
  }, [activeId, selectedId, selected?.pose.exp]);

  useEffect(() => {
    if (!field.current) return;
    const selection = select(field.current);
    const behavior = zoom<SVGSVGElement, unknown>()
      .scaleExtent([0.3, 12])
      .filter((event: MouseEvent | WheelEvent) => {
        const target = event.target;
        return (
          !(
            target instanceof Element &&
            target.closest("[data-geometry-overlay]")
          ) &&
          (!event.ctrlKey || event.type === "wheel") &&
          !event.button
        );
      })
      .on("zoom", (event) => {
        setFieldView({
          x: event.transform.x,
          y: event.transform.y,
          scale: event.transform.k
        });
      });
    fieldZoom.current = behavior;
    selection.call(behavior).on("dblclick.zoom", null);
    return () => {
      fieldZoom.current = null;
      selection.on(".zoom", null);
    };
  }, []);

  useEffect(() => {
    setPlaying(false);
    setAnimationTime(0);
  }, [activeId, sessionRevision]);

  useEffect(() => {
    if (!playing || duration <= 0) return;
    let last = performance.now();
    let animation = 0;
    const advance = (now: number) => {
      const elapsed = (now - last) / 1000;
      last = now;
      setAnimationTime((current) => (current + elapsed) % duration);
      animation = requestAnimationFrame(advance);
    };
    animation = requestAnimationFrame(advance);
    return () => cancelAnimationFrame(animation);
  }, [duration, playing]);

  useEffect(() => {
    if (playing && duration <= 0) setPlaying(false);
  }, [duration, playing]);

  useEffect(() => {
    if (!session.currentLocation || !session.isDirty) return;
    const timer = window.setTimeout(() => {
      void enqueue(async () => {
        if (session.currentLocation && session.isDirty) await saveCurrent();
      }).catch(report);
    }, 250);
    return () => window.clearTimeout(timer);
  }, [revision, session, sessionRevision]);

  useEffect(() => {
    let active = true;
    let unlisten: (() => void) | undefined;
    void tauriWindow
      .getCurrentWindow()
      .onCloseRequested((event) => {
        event.preventDefault();
        void enqueue(async () => {
          if (session.currentLocation) {
            if (session.isDirty) await saveCurrent();
          } else if (!(await prepareUnsaved())) {
            return;
          }
          bulkAbort.current?.abort();
          await Commands.cancelAllV4();
          await tauriWindow.getCurrentWindow().destroy();
        }).catch(report);
      })
      .then(
        (stop) => {
          if (active) unlisten = stop;
          else stop();
        },
        (error: unknown) =>
          toast.error(`Could not register close handler: ${errorText(error)}`)
      );
    return () => {
      active = false;
      unlisten?.();
    };
  }, [document, session]);

  useEffect(() => {
    const undo = (event: KeyboardEvent) => {
      event.preventDefault();
      document.undo();
    };
    const redo = (event: KeyboardEvent) => {
      event.preventDefault();
      document.redo();
    };
    hotkeys("command+z,ctrl+z", undo);
    hotkeys("command+shift+z,ctrl+shift+z,ctrl+y", redo);
    return () => {
      hotkeys.unbind("command+z,ctrl+z", undo);
      hotkeys.unbind("command+shift+z,ctrl+shift+z,ctrl+y", redo);
    };
  }, [document]);

  useEffect(() => {
    const togglePlayback = (event: KeyboardEvent) => {
      if (
        menuOpen ||
        settingsOpen ||
        renameTarget !== undefined ||
        gradientAnchor !== null ||
        fieldMenu !== undefined ||
        (event.target instanceof Element &&
          event.target.closest("button, [role='button'], [role='slider']"))
      )
        return;
      event.preventDefault();
      if (duration <= 0) return;
      if (
        !playback.current.playing &&
        playback.current.animationTime >= duration
      )
        setAnimationTime(0);
      setPlaying(!playback.current.playing);
    };
    hotkeys("space", togglePlayback);
    return () => hotkeys.unbind("space", togglePlayback);
  }, [
    duration,
    menuOpen,
    settingsOpen,
    renameTarget,
    gradientAnchor,
    fieldMenu
  ]);

  useEffect(() => {
    const dialogOpen = (event: KeyboardEvent) =>
      menuOpen ||
      settingsOpen ||
      renameTarget !== undefined ||
      gradientAnchor !== null ||
      fieldMenu !== undefined ||
      (event.target instanceof Element &&
        event.target.closest("input[type='range'], [role='slider']") !== null);
    const generatePath = (event: KeyboardEvent) => {
      if (
        dialogOpen(event) ||
        !activeId ||
        !trajectory ||
        trajectory.params.waypoints.length < 2 ||
        running[activeId]
      )
        return;
      event.preventDefault();
      void generate(activeId).catch((error: unknown) =>
        toast.error(errorText(error))
      );
    };
    const clearSelection = (event: KeyboardEvent) => {
      if (dialogOpen(event)) return;
      event.preventDefault();
      setSelectedId(undefined);
      setConstraintId(undefined);
      setMarkerId(undefined);
      setTool(null);
    };
    const deleteSelection = (event: KeyboardEvent) => {
      if (dialogOpen(event) || !activeId || (!selectedId && !constraintId))
        return;
      event.preventDefault();
      if (selectedId) {
        document.deleteWaypoint(activeId, selectedId);
        setSelectedId(undefined);
      } else if (constraintId) {
        document.editTrajectory(activeId, (path) => {
          path.params.constraints = path.params.constraints.filter(
            (item) => item.uuid !== constraintId
          );
        });
        setConstraintId(undefined);
      }
    };
    const moveSelection = (event: KeyboardEvent) => {
      if (
        dialogOpen(event) ||
        !trajectory ||
        trajectory.params.waypoints.length === 0
      )
        return;
      const points = trajectory.params.waypoints;
      const index = Math.max(
        0,
        points.findIndex((point) => point.uuid === selectedId)
      );
      const next = Math.max(
        0,
        Math.min(
          points.length - 1,
          index +
            (event.key === "ArrowLeft" || event.key.toLowerCase() === "z"
              ? -1
              : 1)
        )
      );
      event.preventDefault();
      selectWaypoint(points[next].uuid);
    };
    const selectTool = (index: number) => (event: KeyboardEvent) => {
      if (dialogOpen(event) || !trajectory) return;
      const item = [
        ...waypointTools,
        ...constraintTools,
        { value: "event" as const }
      ][index];
      if (!item) return;
      event.preventDefault();
      setTool(item.value);
    };
    const changeType = (index: number) => (event: KeyboardEvent) => {
      if (dialogOpen(event) || !selectedId || !activeId) return;
      event.preventDefault();
      setWaypointType(selectedId, waypointTools[index].value);
    };
    const duplicateWaypoint = (event: KeyboardEvent) => {
      if (dialogOpen(event) || !activeId) return;
      event.preventDefault();
      const pose = selected?.pose.val;
      if (selected && !pose) {
        toast.error("The selected waypoint has no valid pose.");
        return;
      }
      createWaypoint(
        pose?.translation.x ?? 0,
        pose?.translation.y ?? 0,
        "pose",
        pose?.rotation.radians ?? 0
      );
    };
    const nudge = (event: KeyboardEvent) => {
      if (
        dialogOpen(event) ||
        !activeId ||
        !selectedId ||
        !expression.client ||
        !expression.published
      )
        return;
      event.preventDefault();
      const key = event.key.toLowerCase();
      const id =
        key === "a" || key === "d"
          ? "x"
          : key === "w" || key === "s"
            ? "y"
            : "heading";
      const delta =
        id === "heading"
          ? (event.shiftKey ? Math.PI / 4 : Math.PI / 16) *
            (key === "q" ? 1 : -1)
          : (event.shiftKey ? 0.5 : 0.1) *
            (key === "d" || key === "w" ? 1 : -1);
      const client = expression.client;
      const session = document.sessionRevision;
      const variables = document.variablesRevision;
      keyboardEdits.current = keyboardEdits.current
        .then(async () => {
          const identity = keyboardSelection.current;
          const point = document.trajectories
            .get(activeId)
            ?.document.params.waypoints.find(
              (item) => item.uuid === selectedId
            );
          if (
            !point ||
            identity.activeId !== activeId ||
            identity.selectedId !== selectedId ||
            identity.client !== client ||
            !identity.published ||
            identity.draft !== point.pose.exp ||
            document.sessionRevision !== session ||
            document.variablesRevision !== variables
          ) {
            throw new Error("The waypoint changed before the keyboard edit.");
          }
          const source = point.pose.exp;
          const current = () => {
            const identity = keyboardSelection.current;
            return (
              identity.activeId === activeId &&
              identity.selectedId === selectedId &&
              identity.client === client &&
              identity.published &&
              identity.draft === source &&
              document.sessionRevision === session &&
              document.variablesRevision === variables &&
              document.trajectories
                .get(activeId)
                ?.document.params.waypoints.find(
                  (item) => item.uuid === selectedId
                )?.pose.exp === source
            );
          };
          const abort = new AbortController();
          const geometry = await client.analyzeGeometryHandles(
            source,
            abort.signal
          );
          const component = geometry.components.find((item) => item.id === id);
          if (geometry.type !== "Pose" || !component?.editable)
            throw new Error(`The waypoint ${id} component cannot be edited.`);
          if (!current())
            throw new Error("The waypoint changed during the keyboard edit.");
          const rewritten = await client.editGeometryHandle(
            geometry.handleId,
            [{ id, value: component.value + delta }],
            abort.signal
          );
          if (!current())
            throw new Error("The waypoint changed during the keyboard edit.");
          const updated = await client.analyzeGeometryHandles(
            rewritten,
            abort.signal
          );
          if (!current() || updated.type !== "Pose")
            throw new Error("The waypoint changed during the keyboard edit.");
          const value = (name: string) => {
            const entry = updated.components.find((item) => item.id === name);
            if (!entry || !Number.isFinite(entry.value))
              throw new Error(`Missing waypoint component ${name}.`);
            return entry.value;
          };
          flushSync(() => {
            document.editTrajectory(activeId, (path) => {
              const item = path.params.waypoints.find(
                (point) => point.uuid === selectedId
              );
              if (!item || item.pose.exp !== source)
                throw new Error(
                  "The waypoint changed during the keyboard edit."
                );
              item.pose = {
                exp: rewritten,
                val: {
                  translation: { x: value("x"), y: value("y") },
                  rotation: { radians: value("heading") }
                }
              };
            });
            setDraft(rewritten);
          });
        })
        .catch((failure: unknown) => {
          toast.error(errorText(failure));
        });
    };
    const zoomField = (event: KeyboardEvent) => {
      if (dialogOpen(event) || !field.current || !fieldZoom.current) return;
      event.preventDefault();
      if (event.key === "0") zoomToFit();
      else
        select(field.current).call(
          fieldZoom.current.scaleBy,
          event.key === "-" ? 0.5 : 2
        );
    };
    const newProject = (event: KeyboardEvent) => {
      if (dialogOpen(event)) return;
      event.preventDefault();
      void enqueue(createProject).catch(report);
    };
    const openFile = (event: KeyboardEvent) => {
      if (dialogOpen(event)) return;
      event.preventDefault();
      void enqueue(openProject).catch(report);
    };
    hotkeys("g,ctrl+g,command+g", generatePath);
    hotkeys("escape", clearSelection);
    hotkeys("backspace,delete", deleteSelection);
    hotkeys("left,right,x,z", moveSelection);
    hotkeys(
      "a,shift+a,d,shift+d,w,shift+w,s,shift+s,q,shift+q,e,shift+e",
      nudge
    );
    hotkeys("f", duplicateWaypoint);
    hotkeys("ctrl+=,command+=,ctrl+-,command+-,ctrl+0,command+0", zoomField);
    const toolKeys = ["1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-"];
    const toolHandlers = toolKeys.map((_key, index) => selectTool(index));
    const typeHandlers = waypointTools.map((_item, index) => changeType(index));
    toolKeys.forEach((key, index) => hotkeys(key, toolHandlers[index]));
    typeHandlers.forEach((handler, index) =>
      hotkeys(`shift+${index + 1}`, handler)
    );
    hotkeys("ctrl+n,command+n", newProject);
    hotkeys("ctrl+o,command+o", openFile);
    return () => {
      hotkeys.unbind("g,ctrl+g,command+g", generatePath);
      hotkeys.unbind("escape", clearSelection);
      hotkeys.unbind("backspace,delete", deleteSelection);
      hotkeys.unbind("left,right,x,z", moveSelection);
      hotkeys.unbind(
        "a,shift+a,d,shift+d,w,shift+w,s,shift+s,q,shift+q,e,shift+e",
        nudge
      );
      hotkeys.unbind("f", duplicateWaypoint);
      hotkeys.unbind(
        "ctrl+=,command+=,ctrl+-,command+-,ctrl+0,command+0",
        zoomField
      );
      toolKeys.forEach((key, index) =>
        hotkeys.unbind(key, toolHandlers[index])
      );
      typeHandlers.forEach((handler, index) =>
        hotkeys.unbind(`shift+${index + 1}`, handler)
      );
      hotkeys.unbind("ctrl+n,command+n", newProject);
      hotkeys.unbind("ctrl+o,command+o", openFile);
    };
  }, [
    activeId,
    constraintId,
    document,
    draft,
    expression.client,
    expression.generator,
    expression.published,
    fieldMenu,
    gradientAnchor,
    menuOpen,
    renameTarget,
    running,
    selectedId,
    selected,
    settingsOpen,
    trajectory
  ]);

  function uniqueName(base: string) {
    let name = base;
    let index = 2;
    const names = new Set(
      document.contents.trajectories.map((item) => item.fileName.toLowerCase())
    );
    while (names.has(`${name}.traj`.toLowerCase())) name = `${base}${index++}`;
    return name;
  }

  function addPath() {
    const name = uniqueName("NewPath");
    const next = newTrajectory(name);
    document.addTrajectory({ fileName: `${name}.traj`, document: next });
    setActiveId(next.uuid);
    setSelectedId(undefined);
    setConstraintId(undefined);
    setMarkerId(undefined);
  }

  function duplicatePath() {
    if (!activeId || !trajectory) return;
    const name = uniqueName(`${trajectory.name}Copy`);
    const next = document.duplicateTrajectory(activeId, name, `${name}.traj`);
    setActiveId(next);
    setSelectedId(undefined);
    setConstraintId(undefined);
    setMarkerId(undefined);
  }

  function renamePath() {
    if (!renameTarget) return;
    try {
      if (document.sessionRevision !== renameTarget.sessionRevision) {
        throw new Error("The project changed before renaming the path.");
      }
      if (
        document.trajectories.get(renameTarget.uuid)?.document.name !==
        renameTarget.originalName
      ) {
        throw new Error("The path changed before renaming.");
      }
      document.renameTrajectory(renameTarget.uuid, renameDraft);
      setRenameTarget(undefined);
    } catch (error) {
      toast.error(errorText(error));
    }
  }

  function selectWaypoint(uuid: string) {
    if (uuid !== selectedId) {
      setDraft(
        trajectory?.params.waypoints.find((point) => point.uuid === uuid)?.pose
          .exp ?? ""
      );
    }
    setSelectedId(uuid);
    setConstraintId(undefined);
    setMarkerId(undefined);
  }

  function reorderWaypoints(result: DropResult) {
    const drag = waypointDrag.current;
    waypointDrag.current = undefined;
    if (!result.destination || result.destination.index === result.source.index)
      return;
    try {
      const current = drag && document.trajectories.get(drag.trajectoryId);
      if (
        !drag ||
        drag.trajectoryId !== activeId ||
        drag.sessionRevision !== document.sessionRevision ||
        !current ||
        current.document.params.waypoints.length !== drag.order.length ||
        current.document.params.waypoints.some(
          (point, index) => point.uuid !== drag.order[index]
        ) ||
        drag.order[result.source.index] !== result.draggableId
      ) {
        throw new Error("The waypoint list changed while dragging.");
      }
      document.editTrajectory(drag.trajectoryId, (path) => {
        const points = path.params.waypoints;
        const [point] = points.splice(result.source.index, 1);
        points.splice(result.destination!.index, 0, point);
      });
    } catch (error) {
      toast.error(errorText(error));
    }
  }

  function addConstraint(
    type: Constraint["data"]["type"],
    from: string,
    to?: string
  ) {
    if (!activeId || !trajectory) return;
    let data: Constraint["data"];
    switch (type) {
      case "StopPoint":
        data = { type };
        break;
      case "MaxLinearVelocity":
        data = { type, max: { exp: "3 m/s", val: 3 } };
        break;
      case "MaxLinearAcceleration":
        data = { type, max: { exp: "3 m/s^2", val: 3 } };
        break;
      case "MaxAngularVelocity":
        data = { type, max: { exp: "3 rad/s", val: 3 } };
        break;
      case "PointAt":
        data = {
          type,
          target: { exp: "Translation(0 m, 0 m)", val: { x: 0, y: 0 } },
          heading: { exp: "Rotation(0 rad)", val: { radians: 0 } },
          tolerance: { exp: "1 deg", val: Math.PI / 180 }
        };
        break;
      case "Heading":
        data = {
          type,
          heading: { exp: "Rotation(0 rad)", val: { radians: 0 } },
          tolerance: { exp: "1 deg", val: Math.PI / 180 }
        };
        break;
    }
    const uuid = crypto.randomUUID();
    document.editTrajectory(activeId, (path) => {
      path.params.constraints.push({
        uuid,
        from: { uuid: from },
        ...(to === undefined ? {} : { to: { uuid: to } }),
        enabled: true,
        data
      });
    });
    setSelectedId(undefined);
    setMarkerId(undefined);
    setConstraintId(uuid);
  }

  function addMarker(waypointId: string) {
    if (!activeId || !trajectory) return;
    const uuid = crypto.randomUUID();
    const target = { uuid: waypointId };
    document.editTrajectory(activeId, (path) => {
      path.events.push({
        uuid,
        name: "Marker",
        enabled: true,
        from: {
          target,
          targetTime: anchorTime(path, target),
          offset: { exp: "0 s", val: 0 }
        }
      });
    });
    setSelectedId(undefined);
    setConstraintId(undefined);
    setMarkerId(uuid);
  }

  function createWaypoint(
    x: number,
    y: number,
    kind: WaypointTool,
    heading = 0
  ) {
    if (!activeId) return;
    const uuid = crypto.randomUUID();
    document.editTrajectory(activeId, (path) => {
      path.params.waypoints.push({
        uuid,
        pose: {
          exp: `Pose(${x} m, ${y} m, ${heading} rad)`,
          val: { translation: { x, y }, rotation: { radians: heading } }
        },
        intervals: 10,
        overrideIntervals: false,
        fixTranslation: kind === "pose" || kind === "translation",
        fixHeading: kind === "pose" || kind === "heading",
        split: false
      });
    });
    selectWaypoint(uuid);
  }

  function addWaypoint(event: React.MouseEvent<SVGSVGElement>) {
    const kind = waypointTools.find((item) => item.value === tool)?.value;
    if (!activeId || !frame.current || !kind) return;
    const matrix = frame.current.getScreenCTM();
    if (!matrix) {
      toast.error("Could not determine field coordinates.");
      return;
    }
    const point = new DOMPoint(event.clientX, event.clientY).matrixTransform(
      matrix.inverse()
    );
    createWaypoint(
      Number(point.x.toFixed(3)),
      Number(point.y.toFixed(3)),
      kind
    );
  }

  function setWaypointType(uuid: string, kind: WaypointTool) {
    if (!activeId) return;
    document.editTrajectory(activeId, (path) => {
      const point = path.params.waypoints.find((item) => item.uuid === uuid);
      if (!point) throw new Error("Waypoint no longer exists.");
      point.fixTranslation = kind === "pose" || kind === "translation";
      point.fixHeading = kind === "pose" || kind === "heading";
    });
  }

  function placeOnWaypoint(waypointId: string) {
    if (!trajectory || !activeId) return;
    if (tool === "event") {
      addMarker(waypointId);
      return;
    }
    const selectedTool = constraintTools.find((item) => item.value === tool);
    if (!selectedTool) return;
    const type = selectedTool.value;
    addConstraint(
      type,
      waypointId,
      type === "StopPoint" ? undefined : waypointId
    );
  }

  async function generate(uuid: string) {
    if (!expression.generator)
      throw new Error("Expression service unavailable");
    setRunning((current) => ({ ...current, [uuid]: true }));
    try {
      await expression.generator.generate(uuid, (message) => {
        if (message.event === "incompleteTrajectory") {
          try {
            const decoded = decodeProgressSamples(message);
            setProgress((current) => ({ ...current, [uuid]: decoded.samples }));
          } catch (error) {
            toast.error(`Invalid generation progress: ${errorText(error)}`);
          }
        } else if (message.event === "error") {
          toast.error(message.payload.message);
        }
      });
    } finally {
      setRunning((current) => ({ ...current, [uuid]: false }));
      setProgress((current) => {
        const next = { ...current };
        delete next[uuid];
        return next;
      });
    }
  }

  async function generateMultiple(outdatedOnly: boolean) {
    if (bulkAbort.current)
      throw new Error("Batch generation is already running");
    if (
      !expression.generator ||
      !expression.documentClient ||
      !expression.published
    ) {
      throw new Error("A valid current expression context is required");
    }
    const client = expression.documentClient;
    const abort = new AbortController();
    bulkAbort.current = abort;
    setBulkRunning(true);
    const session = document.sessionRevision;
    const variables = document.variablesRevision;
    const ids = document.contents.trajectories
      .filter(
        (item) =>
          item.document.params.waypoints.length >= 2 &&
          !running[item.document.uuid]
      )
      .map((item) => item.document.uuid);
    if (activeId && ids.includes(activeId)) {
      ids.splice(ids.indexOf(activeId), 1);
      ids.unshift(activeId);
    }
    const errors: string[] = [];
    try {
      const count = await Commands.getWorkerCount();
      if (!Number.isSafeInteger(count) || count < 1) {
        throw new Error("Invalid generator worker count");
      }
      const worker = async () => {
        while (!abort.signal.aborted) {
          if (
            document.sessionRevision !== session ||
            document.variablesRevision !== variables
          ) {
            abort.abort();
            errors.push(
              "The expression context changed during batch generation."
            );
            return;
          }
          const uuid = ids.shift();
          if (!uuid) return;
          const entry = document.trajectories.get(uuid);
          if (!entry) {
            errors.push("A path was deleted during batch generation.");
            continue;
          }
          const current = entry.document;
          try {
            if (
              outdatedOnly &&
              current.output &&
              current.snapshot &&
              current.config
            ) {
              const evaluated = await client.evaluateMotion(
                structuredClone(current),
                abort.signal
              );
              if (abort.signal.aborted) return;
              if (
                document.sessionRevision !== session ||
                document.variablesRevision !== variables ||
                document.trajectories.get(uuid)?.document !== current
              ) {
                throw new Error("Path changed while checking freshness");
              }
              if (
                sameGenerationInputs(
                  {
                    config: current.config,
                    trajectory: { ...current, params: current.snapshot }
                  },
                  evaluated
                )
              ) {
                continue;
              }
            }
            if (!abort.signal.aborted) {
              bulkActive.current.add(uuid);
              try {
                await generate(uuid);
              } finally {
                bulkActive.current.delete(uuid);
              }
            }
          } catch (error) {
            if (!abort.signal.aborted)
              errors.push(`${current.name}: ${errorText(error)}`);
          }
        }
      };
      await Promise.all(
        Array.from({ length: Math.min(count, ids.length) }, worker)
      );
      if (errors.length) throw new Error(errors.join("\n"));
    } finally {
      if (bulkAbort.current === abort) bulkAbort.current = null;
      setBulkRunning(false);
    }
  }

  const samples = activeId
    ? (progress[activeId] ?? trajectory?.output?.trajectory.samples ?? [])
    : [];
  const floorSpeed = robotConfig
    ? (robotConfig.motor.freeSpeed / robotConfig.gearing) * robotConfig.radius
    : 0;
  const validFloorSpeed = Number.isFinite(floorSpeed) && floorSpeed > 0;
  const fitPoints =
    trajectory?.params.waypoints.flatMap((point) =>
      point.pose.val ? [point.pose.val.translation] : []
    ) ?? [];
  const pointCount = trajectory?.params.waypoints.length ?? 0;
  const savedRange = (activeId && visibleRanges[activeId]) || [
    0,
    Math.max(0, pointCount - 1)
  ];
  const visibleStart = Math.min(savedRange[0], Math.max(0, pointCount - 1));
  const visibleEnd = Math.max(
    visibleStart,
    Math.min(savedRange[1], Math.max(0, pointCount - 1))
  );
  const visibleWaypoint = (index: number) =>
    !layers.focus || (index >= visibleStart && index <= visibleEnd);
  function zoomToFit() {
    if (!field.current || !fieldZoom.current || fitPoints.length === 0) return;
    const xs = fitPoints.map((point) => point.x);
    const ys = fitPoints.map((point) => point.y);
    const minX = Math.min(...xs);
    const maxX = Math.max(...xs);
    const minY = Math.min(...ys);
    const maxY = Math.max(...ys);
    const bounds = field.current.viewBox.baseVal;
    const scale = Math.max(
      0.3,
      Math.min(
        1.7,
        bounds.width / (maxX - minX + 2),
        bounds.height / (maxY - minY + 2)
      )
    );
    select(field.current).call(
      fieldZoom.current.transform,
      zoomIdentity
        .translate((-scale * (minX + maxX)) / 2, (scale * (minY + maxY)) / 2)
        .scale(scale)
    );
  }
  return (
    <div className="App">
      {document.project.codegen && (
        <div
          role={
            !session.currentLocation ||
            session.isDirty ||
            saveState !== "saved" ||
            codegenStatus?.warning
              ? "alert"
              : "status"
          }
          style={{ whiteSpace: "pre-line" }}
        >
          {!session.currentLocation
            ? "Save the project to generate code."
            : session.isDirty || saveState !== "saved"
              ? "Code generation is paused until project files are saved; previous files may be stale."
              : codegenStatus?.session === sessionRevision &&
                  codegenStatus.revision === revision
                ? codegenStatus.message
                : "Updating generated code..."}
          {codegenStatus?.warning &&
            codegenStatus.session === sessionRevision &&
            codegenStatus.revision === revision &&
            document.project.codegen.language === "Java" &&
            !session.isDirty &&
            saveState === "saved" && (
              <Button
                size="small"
                onClick={() => setCodegenAttempt((value) => value + 1)}
              >
                Retry code generation
              </Button>
            )}
        </div>
      )}
      <div style={{ maxHeight: "20vh", overflowY: "auto", flexShrink: 0 }}>
        {Array.from(document.trajectories.values()).flatMap(
          ({ document: path }) => [
            ...path.params.waypoints
              .filter(
                (point) => path.uuid !== activeId || point.uuid !== selectedId
              )
              .map((point) => (
                <WaypointPreview
                  key={`${path.uuid}:waypoint:${point.uuid}`}
                  document={document}
                  trajectoryId={path.uuid}
                  waypointId={point.uuid}
                  label={`${path.name}, waypoint ${path.params.waypoints.indexOf(point) + 1} preview`}
                />
              )),
            ...path.events
              .filter(
                (marker) => path.uuid !== activeId || marker.uuid !== markerId
              )
              .map((marker) => (
                <MarkerPreview
                  key={`${path.uuid}:marker:${marker.uuid}`}
                  document={document}
                  trajectoryId={path.uuid}
                  markerId={marker.uuid}
                  label={`${path.name}, ${marker.name} offset`}
                />
              ))
          ]
        )}
      </div>
      <div className="Page">
        <Drawer open={menuOpen} onClose={() => setMenuOpen(false)}>
          <div
            style={{
              width: "var(--sidebar-width)",
              height: "100%",
              background: "var(--background-dark-gray)"
            }}
          >
            <div
              style={{
                height: "var(--top-nav-height)",
                display: "flex",
                alignItems: "center",
                borderBottom: "thin solid var(--divider-gray)"
              }}
            >
              <IconButton
                aria-label="Close main menu"
                onClick={() => setMenuOpen(false)}
              >
                <MenuIcon />
              </IconButton>
              Choreo v{version}
            </div>
            <List>
              <ListItemButton
                onClick={() => {
                  setMenuOpen(false);
                  setSettingsOpen(true);
                }}
              >
                <Settings /> <ListItemText primary="Document Settings" />
              </ListItemButton>
              <ListItemButton
                onClick={() => void enqueue(openProject).catch(report)}
              >
                <FolderOpen /> <ListItemText primary="Open Project" />
              </ListItemButton>
              <ListItemButton
                onClick={() =>
                  void enqueue(async () => {
                    if (!(await saveCurrent())) await saveAs();
                  }).catch(report)
                }
              >
                <Save /> <ListItemText primary="Save Project" />
              </ListItemButton>
              <ListItemButton
                onClick={() => void enqueue(saveAs).catch(report)}
              >
                <Save /> <ListItemText primary="Save Project As" />
              </ListItemButton>
              <ListItemButton
                onClick={() => void enqueue(createProject).catch(report)}
              >
                <Add /> <ListItemText primary="New Project" />
              </ListItemButton>
              <ListItemButton
                onClick={() => {
                  const snapshot = structuredClone(document.contents);
                  void Commands.openV4DiagnosticZip(
                    snapshot.project,
                    snapshot.trajectories.map((item) => item.document),
                    snapshot.variablesSource
                  ).catch((error: unknown) => toast.error(errorText(error)));
                }}
              >
                <Save /> <ListItemText primary="Export Diagnostic Report" />
              </ListItemButton>
              <Divider />
              <div style={{ padding: 16, overflowWrap: "anywhere" }}>
                {session.currentLocation ? (
                  <>
                    <div>
                      Project saved at
                      <Tooltip title="Copy full path to clipboard">
                        <IconButton
                          aria-label="Copy project location"
                          size="small"
                          onClick={() => {
                            const location = session.currentLocation;
                            if (location)
                              void navigator.clipboard
                                .writeText(location.root)
                                .catch((error: unknown) =>
                                  toast.error(errorText(error))
                                );
                          }}
                        >
                          <ContentCopy fontSize="small" />
                        </IconButton>
                      </Tooltip>
                      <Tooltip title="Reveal in Files App">
                        <IconButton
                          aria-label="Reveal project location"
                          size="small"
                          onClick={() => {
                            const location = session.currentLocation;
                            if (location)
                              void Commands.openInExplorer(location.root).catch(
                                (error: unknown) =>
                                  toast.error(errorText(error))
                              );
                          }}
                        >
                          <OpenInNew fontSize="small" />
                        </IconButton>
                      </Tooltip>
                    </div>
                    <div>{session.currentLocation.root}</div>
                    {saveTime && <div>at {saveTime.toLocaleString()}.</div>}
                  </>
                ) : (
                  <>
                    Project not saved.
                    <br />
                    Click &quot;Save Project&quot; above to save.
                  </>
                )}
              </div>
            </List>
          </div>
        </Drawer>
        <Modal open={settingsOpen} onClose={() => setSettingsOpen(false)}>
          <div
            style={{
              position: "absolute",
              top: "50%",
              left: "50%",
              transform: "translate(-50%, -50%)",
              width: "min(900px, 90vw)",
              maxHeight: "90vh",
              background: "var(--background-light-gray)",
              color: "white",
              borderRadius: 10,
              display: "flex",
              flexDirection: "column"
            }}
          >
            <div style={{ display: "flex", justifyContent: "space-between" }}>
              <Tabs
                value={settingsTab}
                onChange={(_event, value: number) => setSettingsTab(value)}
                aria-label="Document settings"
                textColor="inherit"
                sx={{
                  margin: "8px",
                  ".MuiTabs-indicator": {
                    backgroundColor: "var(--select-yellow)"
                  },
                  ".Mui-selected": { color: "white" }
                }}
              >
                <Tab label="Robot Config" />
                <Tab label="Controls" />
                <Tab label="Code Generation" />
              </Tabs>
              <IconButton
                aria-label="Close settings"
                onClick={() => setSettingsOpen(false)}
              >
                <Close />
              </IconButton>
            </div>
            <div
              role="tabpanel"
              style={{ padding: "8px 16px 16px", overflowY: "auto" }}
            >
              {settingsTab === 0 && <RobotConfigSummary document={document} />}
              {settingsTab === 1 && <KeyboardShortcutsPanel />}
              {settingsTab === 2 && (
                <CodegenSettings
                  key={document.sessionRevision}
                  document={document}
                  session={session}
                />
              )}
            </div>
          </div>
        </Modal>
        <div style={{ display: "flex", flex: 1, minHeight: 0 }}>
          <div className={sidebarStyles.Container}>
            <div
              role="separator"
              aria-label="Resize sidebar"
              aria-orientation="vertical"
              className={sidebarStyles.ResizeHandle}
              onPointerDown={(event) => {
                event.preventDefault();
                resizingSidebar.current = true;
                event.currentTarget.setPointerCapture(event.pointerId);
              }}
              onPointerMove={(event) => {
                if (!resizingSidebar.current) return;
                const width = Math.max(260, Math.min(560, event.clientX));
                window.document.documentElement.style.setProperty(
                  "--sidebar-width",
                  `${width}px`
                );
              }}
              onPointerUp={() => {
                resizingSidebar.current = false;
              }}
              onPointerCancel={() => {
                resizingSidebar.current = false;
              }}
              onLostPointerCapture={() => {
                resizingSidebar.current = false;
              }}
            />
            <div
              style={{
                height: "var(--top-nav-height)",
                display: "flex",
                alignItems: "center"
              }}
            >
              <IconButton
                aria-label="Main Menu"
                onClick={() => setMenuOpen(true)}
              >
                <MenuIcon />
              </IconButton>
              Choreo
              <span style={{ flex: 1 }} />
              <Tooltip title={saveState === "error" ? "Retry save" : saveState}>
                <IconButton
                  aria-label="Save project"
                  onClick={() =>
                    void enqueue(async () => {
                      if (!(await saveCurrent())) await saveAs();
                    }).catch(report)
                  }
                >
                  <Save color={saveState === "error" ? "error" : "inherit"} />
                </IconButton>
              </Tooltip>
              <IconButton
                aria-label="Undo"
                disabled={!document.history.canUndo}
                onClick={() => document.undo()}
              >
                <Undo />
              </IconButton>
              <IconButton
                aria-label="Redo"
                disabled={!document.history.canRedo}
                onClick={() => document.redo()}
              >
                <Redo />
              </IconButton>
            </div>
            <Divider />
            <div
              className={sidebarStyles.SidebarHeading}
              style={{ gridTemplateColumns: "auto repeat(5, 33.6px)" }}
            >
              PATHS
              <Tooltip title="Sort by Alphabetical Order">
                <IconButton
                  aria-label="Sort paths alphabetically"
                  aria-pressed={sortPaths}
                  size="small"
                  color={sortPaths ? "primary" : "default"}
                  onClick={() => setSortPaths((current) => !current)}
                >
                  <Abc />
                </IconButton>
              </Tooltip>
              <Tooltip title={bulkRunning ? "Cancel Batch" : "Generate All"}>
                <span>
                  <IconButton
                    aria-label={bulkRunning ? "Cancel Batch" : "Generate All"}
                    size="small"
                    disabled={!bulkRunning && !expression.published}
                    onClick={() => {
                      if (bulkRunning) {
                        bulkAbort.current?.abort();
                        const generator = expression.generator;
                        if (generator) {
                          void Promise.allSettled(
                            [...bulkActive.current].map((uuid) =>
                              generator.cancel(uuid)
                            )
                          ).then((results) => {
                            for (const result of results) {
                              if (result.status === "rejected") {
                                toast.error(errorText(result.reason));
                              }
                            }
                          });
                        }
                      } else {
                        void generateMultiple(false).catch((error: unknown) =>
                          toast.error(errorText(error))
                        );
                      }
                    }}
                  >
                    {bulkRunning ? <Close /> : <ShapeLine />}
                  </IconButton>
                </span>
              </Tooltip>
              <Tooltip title="Generate All Outdated">
                <span>
                  <IconButton
                    aria-label="Generate All Outdated"
                    size="small"
                    disabled={bulkRunning || !expression.published}
                    onClick={() =>
                      void generateMultiple(true).catch((error: unknown) =>
                        toast.error(errorText(error))
                      )
                    }
                  >
                    <PlayArrow />
                  </IconButton>
                </span>
              </Tooltip>
              <Tooltip title="Duplicate Path">
                <span>
                  <IconButton
                    aria-label="Duplicate Path"
                    size="small"
                    disabled={!trajectory}
                    onClick={duplicatePath}
                  >
                    <ContentCopy />
                  </IconButton>
                </span>
              </Tooltip>
              <IconButton aria-label="Add Path" size="small" onClick={addPath}>
                <Add />
              </IconButton>
            </div>
            <Divider />
            <TextField
              size="small"
              placeholder="Search paths..."
              value={pathSearch}
              error={!!searchError}
              helperText={searchError}
              onChange={(event) => setPathSearch(event.target.value)}
              slotProps={{
                htmlInput: { "aria-label": "Search paths" },
                input: {
                  startAdornment: <Search sx={{ color: "gray", mr: 0.5 }} />,
                  endAdornment: (
                    <>
                      <Tooltip
                        title={
                          pathSearchRegex
                            ? "Disable regex search"
                            : "Enable regex search"
                        }
                      >
                        <IconButton
                          aria-label="Regex search"
                          aria-pressed={pathSearchRegex}
                          size="small"
                          color={pathSearchRegex ? "primary" : "default"}
                          onClick={() =>
                            setPathSearchRegex((current) => !current)
                          }
                        >
                          Re
                        </IconButton>
                      </Tooltip>
                      {pathSearch && (
                        <IconButton
                          aria-label="Clear path search"
                          size="small"
                          onClick={() => setPathSearch("")}
                        >
                          <Clear />
                        </IconButton>
                      )}
                    </>
                  )
                }
              }}
              sx={{ margin: "8px" }}
            />
            <Divider />
            <div
              role="region"
              aria-label="Paths"
              className={sidebarStyles.Sidebar}
              style={{ maxHeight: 300 }}
            >
              {visiblePaths.map((item) => (
                <Fragment key={item.document.uuid}>
                  <div
                    className={`${sidebarStyles.SidebarItem} ${activeId === item.document.uuid ? sidebarStyles.Selected : ""}`}
                  >
                    <Tooltip title="Generate Path">
                      <span>
                        <IconButton
                          className={sidebarStyles.SidebarIcon}
                          aria-label={`Generate ${item.document.name}`}
                          disabled={
                            !expression.published || running[item.document.uuid]
                          }
                          onClick={() =>
                            void generate(item.document.uuid).catch(
                              (error: unknown) => toast.error(errorText(error))
                            )
                          }
                        >
                          {item.document.output ? (
                            <Route
                              htmlColor={
                                activeId === item.document.uuid
                                  ? "var(--select-yellow)"
                                  : "var(--accent-purple)"
                              }
                            />
                          ) : (
                            <ShapeLine
                              htmlColor={
                                activeId === item.document.uuid
                                  ? "var(--select-yellow)"
                                  : "var(--accent-purple)"
                              }
                            />
                          )}
                        </IconButton>
                      </span>
                    </Tooltip>
                    {renameTarget?.uuid === item.document.uuid ? (
                      <TextField
                        autoFocus
                        variant="standard"
                        size="small"
                        inputProps={{ "aria-label": "Path name" }}
                        value={renameDraft}
                        onFocus={(event) => event.target.select()}
                        onChange={(event) => setRenameDraft(event.target.value)}
                        onBlur={renamePath}
                        onKeyDown={(event) => {
                          if (event.key === "Enter")
                            event.currentTarget.querySelector("input")?.blur();
                          if (event.key === "Escape")
                            setRenameTarget(undefined);
                        }}
                      />
                    ) : (
                      <button
                        style={{
                          color: "inherit",
                          background: "none",
                          border: 0,
                          textAlign: "left"
                        }}
                        onClick={() => {
                          setActiveId(item.document.uuid);
                          setSelectedId(undefined);
                          setConstraintId(undefined);
                          setMarkerId(undefined);
                        }}
                        onDoubleClick={() => {
                          setRenameDraft(item.document.name);
                          setRenameTarget({
                            uuid: item.document.uuid,
                            sessionRevision,
                            originalName: item.document.name
                          });
                        }}
                      >
                        {item.document.name}
                      </button>
                    )}
                    <span style={{ display: "flex" }}>
                      <IconButton
                        aria-label={`Rename ${item.document.name}`}
                        size="small"
                        onClick={() => {
                          setRenameDraft(item.document.name);
                          setRenameTarget({
                            uuid: item.document.uuid,
                            sessionRevision,
                            originalName: item.document.name
                          });
                        }}
                      >
                        <Edit />
                      </IconButton>
                      <IconButton
                        aria-label={`Path config ${item.document.name}`}
                        size="small"
                        onClick={() =>
                          setExpandedPaths((current) =>
                            current.includes(item.document.uuid)
                              ? current.filter(
                                  (id) => id !== item.document.uuid
                                )
                              : [...current, item.document.uuid]
                          )
                        }
                      >
                        <Settings />
                      </IconButton>
                      <IconButton
                        aria-label={`Delete ${item.document.name}`}
                        size="small"
                        onClick={(event) => {
                          event.stopPropagation();
                          void ask(`Delete "${item.document.name}"?`, {
                            title: "Delete Path",
                            kind: "warning"
                          })
                            .then((confirmed) => {
                              if (!confirmed) return;
                              if (
                                document.sessionRevision !== sessionRevision
                              ) {
                                throw new Error(
                                  "The project changed before deleting the path."
                                );
                              }
                              if (
                                !document.trajectories.has(item.document.uuid)
                              ) {
                                throw new Error(
                                  "The path was already deleted."
                                );
                              }
                              document.removeTrajectory(item.document.uuid);
                              setActiveId((current) =>
                                current === item.document.uuid
                                  ? document.contents.trajectories[0]?.document
                                      .uuid
                                  : current
                              );
                              setSelectedId(undefined);
                              setConstraintId(undefined);
                              setMarkerId(undefined);
                            })
                            .catch((error: unknown) =>
                              toast.error(errorText(error))
                            );
                        }}
                      >
                        <Delete />
                      </IconButton>
                    </span>
                  </div>
                  {expandedPaths.includes(item.document.uuid) && (
                    <div style={{ padding: "0 16px 8px 40px" }}>
                      <ExpressionInputList>
                        <ExpressionField
                          label="dt"
                          description="Target time step for generated trajectory samples"
                          source={item.document.params.targetDt.exp}
                          onCommit={(source) =>
                            document.editTrajectory(
                              item.document.uuid,
                              (path) => {
                                if (
                                  path.params.targetDt.exp !==
                                  item.document.params.targetDt.exp
                                ) {
                                  throw new Error(
                                    "Path configuration changed while editing."
                                  );
                                }
                                path.params.targetDt.exp = source;
                              }
                            )
                          }
                        />
                      </ExpressionInputList>
                    </div>
                  )}
                </Fragment>
              ))}
            </div>
            <Divider />
            <div className={sidebarStyles.SidebarHeading}>FEATURES</div>
            <Divider />
            <div className={sidebarStyles.Sidebar}>
              <Divider
                className={sidebarStyles.SidebarDivider}
                textAlign="left"
              >
                WAYPOINTS
              </Divider>
              {trajectory && trajectory.params.waypoints.length > 0 ? (
                <DragDropContext
                  onDragStart={() => {
                    waypointDrag.current = {
                      trajectoryId: trajectory.uuid,
                      sessionRevision: document.sessionRevision,
                      order: trajectory.params.waypoints.map(
                        (point) => point.uuid
                      )
                    };
                  }}
                  onDragEnd={reorderWaypoints}
                >
                  <Droppable droppableId="waypoints">
                    {(provided, snapshot) => (
                      <div
                        ref={provided.innerRef}
                        {...provided.droppableProps}
                        className={sidebarStyles.WaypointList}
                        style={{
                          outline: snapshot.isDraggingOver
                            ? "2px solid var(--darker-purple)"
                            : "transparent"
                        }}
                      >
                        {trajectory.params.waypoints.map((point, index) => {
                          const type = waypointTool(point);
                          const color =
                            selectedId === point.uuid
                              ? "var(--select-yellow)"
                              : index === 0
                                ? "green"
                                : index ===
                                    trajectory.params.waypoints.length - 1
                                  ? "red"
                                  : "var(--accent-purple)";
                          return (
                            <Draggable
                              key={point.uuid}
                              draggableId={point.uuid}
                              index={index}
                              disableInteractiveElementBlocking
                            >
                              {(item) => (
                                <div
                                  ref={item.innerRef}
                                  {...item.draggableProps}
                                  {...item.dragHandleProps}
                                  aria-label={`Reorder waypoint ${index + 1}`}
                                  className={`${sidebarStyles.SidebarItem} ${selectedId === point.uuid ? sidebarStyles.Selected : ""}`}
                                  onMouseEnter={() =>
                                    setHoveredWaypoint(point.uuid)
                                  }
                                  onMouseLeave={() =>
                                    setHoveredWaypoint(undefined)
                                  }
                                  onClick={() => {
                                    selectWaypoint(point.uuid);
                                    setTool(type.value);
                                  }}
                                >
                                  <span
                                    className={sidebarStyles.SidebarIcon}
                                    style={{ color }}
                                  >
                                    {type.icon}
                                  </span>
                                  <button
                                    aria-label={`Waypoint ${index + 1}`}
                                    className={sidebarStyles.FeatureLabel}
                                    onClick={() => {
                                      selectWaypoint(point.uuid);
                                      setTool(type.value);
                                    }}
                                  >
                                    <span>{type.name}</span>
                                    <span>{index + 1}</span>
                                  </button>
                                  <span
                                    style={{
                                      display: "flex",
                                      alignItems: "center"
                                    }}
                                  >
                                    {!point.fixTranslation &&
                                      !point.fixHeading &&
                                      (index === 0 ||
                                        index ===
                                          trajectory.params.waypoints.length -
                                            1) && (
                                        <Tooltip
                                          title={
                                            index === 0
                                              ? "Cannot start with an empty waypoint."
                                              : "Cannot end with an empty waypoint."
                                          }
                                        >
                                          <WarningAmber
                                            aria-label="Invalid endpoint waypoint"
                                            color="warning"
                                            fontSize="small"
                                          />
                                        </Tooltip>
                                      )}
                                    <Tooltip title="Delete Waypoint">
                                      <IconButton
                                        className={
                                          sidebarStyles.SidebarRightIcon
                                        }
                                        aria-label={`Delete waypoint ${index + 1}`}
                                        size="small"
                                        onClick={(event) => {
                                          event.stopPropagation();
                                          document.deleteWaypoint(
                                            trajectory.uuid,
                                            point.uuid
                                          );
                                          if (selectedId === point.uuid)
                                            setSelectedId(undefined);
                                        }}
                                      >
                                        <Delete />
                                      </IconButton>
                                    </Tooltip>
                                  </span>
                                </div>
                              )}
                            </Draggable>
                          );
                        })}
                        {provided.placeholder}
                      </div>
                    )}
                  </Droppable>
                </DragDropContext>
              ) : (
                <div
                  className={`${sidebarStyles.SidebarItem} ${sidebarStyles.Noninteractible}`}
                >
                  <span />
                  <span className={sidebarStyles.EmptyLabel}>No Waypoints</span>
                </div>
              )}
              <Divider
                className={sidebarStyles.SidebarDivider}
                textAlign="left"
              >
                CONSTRAINTS
              </Divider>
              {trajectory?.params.constraints.map((constraint) => (
                <div
                  className={`${sidebarStyles.SidebarItem} ${constraintId === constraint.uuid ? sidebarStyles.Selected : ""}`}
                  key={constraint.uuid}
                  onMouseEnter={() => setHoveredConstraint(constraint.uuid)}
                  onMouseLeave={() => setHoveredConstraint(undefined)}
                  onClick={() => {
                    setSelectedId(undefined);
                    setMarkerId(undefined);
                    setConstraintId(constraint.uuid);
                  }}
                >
                  <span
                    className={sidebarStyles.SidebarIcon}
                    style={{
                      color:
                        constraintId === constraint.uuid
                          ? "var(--select-yellow)"
                          : constraint.enabled
                            ? "var(--accent-purple)"
                            : "gray"
                    }}
                  >
                    {
                      constraintTools.find(
                        (tool) => tool.value === constraint.data.type
                      )?.icon
                    }
                  </span>
                  <button
                    aria-label={constraint.data.type}
                    className={sidebarStyles.FeatureLabel}
                    style={{ color: constraint.enabled ? "white" : "gray" }}
                    onClick={() => {
                      setSelectedId(undefined);
                      setMarkerId(undefined);
                      setConstraintId(constraint.uuid);
                    }}
                  >
                    <span>
                      {
                        constraintTools.find(
                          (tool) => tool.value === constraint.data.type
                        )?.shortName
                      }
                    </span>
                    <span>
                      {constraintScope(constraint, trajectory.params.waypoints)}
                    </span>
                  </button>
                  <span style={{ display: "flex", alignItems: "center" }}>
                    {[constraint.from, constraint.to].some(
                      (id) =>
                        id !== undefined &&
                        (typeof id === "object"
                          ? !trajectory.params.waypoints.some(
                              (point) => point.uuid === id.uuid
                            )
                          : trajectory.params.waypoints.length === 0)
                    ) && (
                      <Tooltip title="Constraint references a missing waypoint.">
                        <WarningAmber
                          aria-label="Invalid constraint scope"
                          color="warning"
                          fontSize="small"
                        />
                      </Tooltip>
                    )}
                    <Tooltip title="Toggle Constraint">
                      <IconButton
                        className={sidebarStyles.SidebarRightIcon}
                        aria-label={`Toggle ${constraint.data.type} constraint`}
                        size="small"
                        onClick={(event) => {
                          event.stopPropagation();
                          document.editTrajectory(trajectory.uuid, (path) => {
                            const current = path.params.constraints.find(
                              (item) => item.uuid === constraint.uuid
                            );
                            if (!current)
                              throw new Error("Constraint no longer exists");
                            current.enabled = !current.enabled;
                          });
                        }}
                      >
                        {constraint.enabled ? (
                          <CheckBoxOutlined />
                        ) : (
                          <CheckBoxOutlineBlankOutlined />
                        )}
                      </IconButton>
                    </Tooltip>
                    <IconButton
                      className={sidebarStyles.SidebarRightIcon}
                      aria-label={`Delete ${constraint.data.type} constraint`}
                      size="small"
                      onClick={(event) => {
                        event.stopPropagation();
                        document.editTrajectory(trajectory.uuid, (path) => {
                          path.params.constraints =
                            path.params.constraints.filter(
                              (item) => item.uuid !== constraint.uuid
                            );
                        });
                        if (constraintId === constraint.uuid)
                          setConstraintId(undefined);
                      }}
                    >
                      <Delete />
                    </IconButton>
                  </span>
                </div>
              ))}
              {(!trajectory || trajectory.params.constraints.length === 0) && (
                <div
                  className={`${sidebarStyles.SidebarItem} ${sidebarStyles.Noninteractible}`}
                >
                  <span />
                  <span className={sidebarStyles.EmptyLabel}>
                    No Constraints
                  </span>
                </div>
              )}
              <Divider
                className={sidebarStyles.SidebarDivider}
                textAlign="left"
              >
                MARKERS
              </Divider>
              {trajectory?.events.map((event) => (
                <div
                  className={`${sidebarStyles.SidebarItem} ${markerId === event.uuid ? sidebarStyles.Selected : ""}`}
                  key={event.uuid}
                  onClick={() => {
                    setSelectedId(undefined);
                    setConstraintId(undefined);
                    setMarkerId(event.uuid);
                  }}
                >
                  <Room
                    className={sidebarStyles.SidebarIcon}
                    htmlColor={
                      markerId === event.uuid
                        ? "var(--select-yellow)"
                        : "var(--accent-purple)"
                    }
                  />
                  <button
                    aria-label={event.name}
                    className={sidebarStyles.FeatureLabel}
                    onClick={() => {
                      setSelectedId(undefined);
                      setConstraintId(undefined);
                      setMarkerId(event.uuid);
                    }}
                  >
                    <span className={sidebarStyles.TruncatedLabel}>
                      {event.name}
                    </span>
                    <span>
                      {scopeText(
                        event.from.target,
                        trajectory.params.waypoints
                      )}{" "}
                      (
                      {event.from.offset.val === null
                        ? "?"
                        : `${event.from.offset.val >= 0 ? "+" : ""}${event.from.offset.val.toFixed(2)}`}{" "}
                      s)
                    </span>
                  </button>
                  <IconButton
                    className={sidebarStyles.SidebarRightIcon}
                    aria-label={`Delete ${event.name} marker`}
                    size="small"
                    onClick={(click) => {
                      click.stopPropagation();
                      document.editTrajectory(trajectory.uuid, (path) => {
                        path.events = path.events.filter(
                          (item) => item.uuid !== event.uuid
                        );
                      });
                      if (markerId === event.uuid) setMarkerId(undefined);
                    }}
                  >
                    <Delete />
                  </IconButton>
                </div>
              ))}
              {(!trajectory || trajectory.events.length === 0) && (
                <div
                  className={`${sidebarStyles.SidebarItem} ${sidebarStyles.Noninteractible}`}
                >
                  <span />
                  <span className={sidebarStyles.EmptyLabel}>
                    No Event Markers
                  </span>
                </div>
              )}
              <Divider />
            </div>
          </div>
          <div
            style={{
              display: "flex",
              flexDirection: "column",
              flex: 1,
              minWidth: 0
            }}
          >
            <div className={navbarStyles.Container}>
              {[
                waypointTools,
                constraintTools,
                [
                  {
                    value: "event" as const,
                    name: "Event Marker",
                    icon: <Room />
                  }
                ]
              ].map((items, index) => (
                <ToggleButtonGroup
                  key={index}
                  className={navbarStyles.ToggleGroup}
                  exclusive
                  value={tool}
                  onChange={(_event, value: PlacementTool | null) => {
                    if (value !== null) setTool(value);
                  }}
                  aria-label={
                    ["Waypoint tools", "Constraint tools", "Marker tools"][
                      index
                    ]
                  }
                >
                  {items.map((item) => (
                    <Tooltip
                      key={item.value}
                      title={item.name}
                      disableInteractive
                    >
                      <ToggleButton
                        value={item.value}
                        aria-label={item.name}
                        disabled={!trajectory}
                        sx={{
                          color:
                            tool === item.value
                              ? "var(--select-yellow)"
                              : "var(--accent-purple)",
                          "&.Mui-selected": { color: "var(--select-yellow)" }
                        }}
                      >
                        {item.icon}
                      </ToggleButton>
                    </Tooltip>
                  ))}
                </ToggleButtonGroup>
              ))}
            </div>
            <div
              className={fieldStyles.Container}
              style={{ flex: "1 1 0", minHeight: 0 }}
            >
              <svg
                aria-label="Field"
                ref={field}
                viewBox={fieldViewBox}
                style={{ width: "100%", height: "100%", position: "absolute" }}
                onClick={addWaypoint}
                onContextMenu={(event) => {
                  event.preventDefault();
                  const matrix = frame.current?.getScreenCTM();
                  if (!matrix || !activeId) {
                    toast.error("Could not determine field coordinates.");
                    return;
                  }
                  const point = new DOMPoint(
                    event.clientX,
                    event.clientY
                  ).matrixTransform(matrix.inverse());
                  const target =
                    event.target instanceof Element
                      ? (event.target
                          .closest("[data-waypoint-id]")
                          ?.getAttribute("data-waypoint-id") ?? undefined)
                      : undefined;
                  setFieldMenu({
                    x: event.clientX,
                    y: event.clientY,
                    fieldX: point.x,
                    fieldY: point.y,
                    trajectoryId: activeId,
                    sessionRevision,
                    waypointId: target
                  });
                }}
              >
                <g
                  id="rootFrame"
                  transform={`matrix(${fieldView.scale} 0 0 ${-fieldView.scale} ${fieldView.x} ${fieldView.y})`}
                  ref={frame}
                >
                  <defs>
                    <path
                      id="event-marker-icon"
                      d="M12 2C8.13 2 5 5.13 5 9c0 5.25 7 13 7 13s7-7.75 7-13c0-3.87-3.13-7-7-7zm0 9.5c-1.38 0-2.5-1.12-2.5-2.5s1.12-2.5 2.5-2.5 2.5 1.12 2.5 2.5-1.12 2.5-2.5 2.5z"
                    />
                  </defs>
                  <FieldAxisLines />
                  {layers.field && (
                    <g transform={fieldImageTransform}>
                      <Field2026 />
                    </g>
                  )}
                  {layers.grid && <FieldGrid />}
                  {layers.waypoints &&
                    trajectory?.params.waypoints.map((point, index, points) => {
                      const start = point.pose.val?.translation;
                      const end = points[index + 1]?.pose.val?.translation;
                      return start && end ? (
                        <line
                          key={point.uuid}
                          aria-label="Waypoint segment"
                          x1={start.x}
                          y1={start.y}
                          x2={end.x}
                          y2={end.y}
                          stroke="grey"
                          strokeWidth={0.05}
                          pointerEvents="none"
                        />
                      ) : null;
                    })}
                  <g id="trajectory-preview" pointerEvents="none">
                    {layers.trajectory &&
                    (gradient === "None" ||
                      (gradient === "LinearVelocity" && !validFloorSpeed)) ? (
                      <polyline
                        points={samples
                          .map(
                            (sample) =>
                              `${sample.pose.translation.x},${sample.pose.translation.y}`
                          )
                          .join(" ")}
                        stroke="var(--select-yellow)"
                        strokeWidth={0.05}
                        fill="none"
                      />
                    ) : (
                      layers.trajectory &&
                      samples.map((item, index) => {
                        const next = samples[index + 1];
                        if (!next) return null;
                        const section = progress[activeId ?? ""]
                          ? 0
                          : (trajectory?.output?.splits.filter(
                              (split) => split > 0 && split <= index
                            ).length ?? 0);
                        return (
                          <line
                            key={index}
                            x1={item.pose.translation.x}
                            y1={item.pose.translation.y}
                            x2={next.pose.translation.x}
                            y2={next.pose.translation.y}
                            stroke={PathGradients[gradient].function({
                              samples,
                              index,
                              section,
                              floorSpeed
                            })}
                            strokeWidth={0.05}
                          />
                        );
                      })
                    )}
                    {layers.trajectory &&
                      layers.samples &&
                      samples.map((item, index) => (
                        <circle
                          key={index}
                          cx={item.pose.translation.x}
                          cy={item.pose.translation.y}
                          r={0.04}
                          fill="white"
                        />
                      ))}
                  </g>
                  {playbackMarkers.map(({ marker, pose }) => (
                    <g
                      key={marker.uuid}
                      role="button"
                      tabIndex={0}
                      aria-label={`Event marker ${marker.name}`}
                      transform={`translate(${pose.x} ${pose.y}) scale(${0.5 / 24} ${-0.5 / 24}) translate(-12 -22)`}
                      onClick={(event) => {
                        event.stopPropagation();
                        setSelectedId(undefined);
                        setConstraintId(undefined);
                        setMarkerId(marker.uuid);
                      }}
                      onKeyDown={(event) => {
                        if (event.key !== "Enter" && event.key !== " ") return;
                        event.preventDefault();
                        event.stopPropagation();
                        setSelectedId(undefined);
                        setConstraintId(undefined);
                        setMarkerId(marker.uuid);
                      }}
                    >
                      <use
                        href="#event-marker-icon"
                        stroke="black"
                        strokeWidth={1}
                        fill={
                          markerId === marker.uuid
                            ? "var(--select-yellow)"
                            : "var(--darker-purple)"
                        }
                      />
                    </g>
                  ))}
                  {layers.flipped && (
                    <g
                      aria-label="Flipped trajectory preview"
                      transform={allianceFlipTransform}
                      pointerEvents="none"
                    >
                      <use href="#trajectory-preview" />
                      {playbackMarkers.map(({ marker, pose }) => (
                        <use
                          key={marker.uuid}
                          href="#event-marker-icon"
                          transform={`translate(${pose.x} ${pose.y}) scale(${0.5 / 24} ${-0.5 / 24}) translate(-12 -22)`}
                          stroke="black"
                          strokeWidth={1}
                          fill={
                            markerId === marker.uuid
                              ? "var(--select-yellow)"
                              : "var(--darker-purple)"
                          }
                        />
                      ))}
                    </g>
                  )}
                  {activeId &&
                    trajectory &&
                    (constraintId || hoveredConstraint) &&
                    (() => {
                      const item = trajectory.params.constraints.find(
                        (constraint) =>
                          constraint.uuid ===
                          (constraintId ?? hoveredConstraint)
                      );
                      return item ? (
                        <ConstraintGeometry
                          key={item.uuid}
                          document={document}
                          trajectoryId={activeId}
                          constraint={item}
                          frame={frame}
                          selected={item.uuid === constraintId}
                          draft={
                            constraintDraft?.id === item.uuid
                              ? constraintDraft
                              : undefined
                          }
                        />
                      ) : null;
                    })()}
                  {layers.waypoints &&
                    activeId &&
                    trajectory?.params.waypoints.map((point, index, points) =>
                      visibleWaypoint(index) ? (
                        <WaypointHandles
                          key={point.uuid}
                          document={document}
                          trajectoryId={activeId}
                          waypointId={point.uuid}
                          frame={frame}
                          draft={
                            point.uuid === selectedId ? draft : point.pose.exp
                          }
                          index={index}
                          count={points.length}
                          bumpers={robotConfig?.bumpers.vertices}
                          selected={point.uuid === selectedId}
                          hovered={point.uuid === hoveredWaypoint}
                          onSelect={() => selectWaypoint(point.uuid)}
                        />
                      ) : null
                    )}
                  {tool !== "StopPoint" &&
                    tool !== "event" &&
                    constraintTools.some((item) => item.value === tool) &&
                    trajectory?.params.waypoints
                      .slice(0, -1)
                      .map((point, index) => {
                        const next = trajectory.params.waypoints[index + 1];
                        const start = point.pose.val?.translation;
                        const end = next.pose.val?.translation;
                        if (
                          !start ||
                          !end ||
                          !visibleWaypoint(index) ||
                          !visibleWaypoint(index + 1)
                        )
                          return null;
                        return (
                          <g
                            key={`placement-segment-${point.uuid}`}
                            data-geometry-overlay="placement"
                          >
                            <line
                              x1={start.x}
                              y1={start.y}
                              x2={end.x}
                              y2={end.y}
                              stroke="white"
                              strokeWidth={0.05}
                              strokeDasharray={0.2}
                              pointerEvents="none"
                            />
                            <circle
                              role="button"
                              tabIndex={0}
                              aria-label={`Place constraint on segment ${index + 1}-${index + 2}`}
                              cx={(start.x + end.x) / 2}
                              cy={(start.y + end.y) / 2}
                              r={0.2}
                              fill="black"
                              fillOpacity={0.2}
                              stroke="white"
                              strokeWidth={0.05}
                              onClick={(event) => {
                                event.stopPropagation();
                                const type = constraintTools.find(
                                  (item) => item.value === tool
                                )?.value;
                                if (type && type !== "StopPoint")
                                  addConstraint(type, point.uuid, next.uuid);
                              }}
                              onKeyDown={(event) => {
                                if (event.key !== "Enter" && event.key !== " ")
                                  return;
                                event.preventDefault();
                                event.stopPropagation();
                                const type = constraintTools.find(
                                  (item) => item.value === tool
                                )?.value;
                                if (type && type !== "StopPoint")
                                  addConstraint(type, point.uuid, next.uuid);
                              }}
                            />
                          </g>
                        );
                      })}
                  {tool !== null &&
                    !waypointTools.some((item) => item.value === tool) &&
                    trajectory?.params.waypoints.map((point, index) =>
                      point.pose.val && visibleWaypoint(index) ? (
                        <circle
                          key={point.uuid}
                          data-geometry-overlay="placement"
                          role="button"
                          aria-label={`Place ${tool === "event" ? "event marker" : "constraint"} at waypoint ${index + 1}`}
                          tabIndex={0}
                          cx={point.pose.val.translation.x}
                          cy={point.pose.val.translation.y}
                          r={0.2}
                          fill="black"
                          fillOpacity={0.3}
                          stroke="white"
                          strokeWidth={0.05}
                          onClick={(event) => {
                            event.stopPropagation();
                            placeOnWaypoint(point.uuid);
                          }}
                          onKeyDown={(event) => {
                            if (event.key !== "Enter" && event.key !== " ")
                              return;
                            event.preventDefault();
                            event.stopPropagation();
                            placeOnWaypoint(point.uuid);
                          }}
                        />
                      ) : null
                    )}
                  {layers.trajectory && animatedPose && trajectory?.config && (
                    <RobotPreview
                      pose={animatedPose}
                      config={trajectory.config}
                      frame={frame}
                      scale={fieldView.scale}
                    />
                  )}
                  {layers.flipped && (
                    <use
                      href="#robot-preview"
                      transform={allianceFlipTransform}
                      pointerEvents="none"
                    />
                  )}
                </g>
              </svg>
              <Menu
                open={fieldMenu !== undefined}
                onClose={() => setFieldMenu(undefined)}
                anchorReference="anchorPosition"
                anchorPosition={
                  fieldMenu
                    ? { left: fieldMenu.x, top: fieldMenu.y }
                    : undefined
                }
              >
                {waypointTools.map((item) => (
                  <MenuItem
                    key={item.value}
                    onClick={() => {
                      if (!fieldMenu) return;
                      if (
                        fieldMenu.trajectoryId !== activeId ||
                        fieldMenu.sessionRevision !== document.sessionRevision
                      ) {
                        setFieldMenu(undefined);
                        toast.error(
                          "The project or path changed while the field menu was open."
                        );
                        return;
                      }
                      if (fieldMenu.waypointId) {
                        setWaypointType(fieldMenu.waypointId, item.value);
                        selectWaypoint(fieldMenu.waypointId);
                      } else {
                        createWaypoint(
                          Number(fieldMenu.fieldX.toFixed(3)),
                          Number(fieldMenu.fieldY.toFixed(3)),
                          item.value
                        );
                      }
                      setFieldMenu(undefined);
                    }}
                  >
                    {item.icon} {fieldMenu?.waypointId ? "Change to" : "Add"}{" "}
                    {item.name}
                  </MenuItem>
                ))}
              </Menu>
              <div className={viewStyles.ViewOptionsPanel}>
                <Tooltip title="Zoom to fit trajectory" disableInteractive>
                  <span>
                    <IconButton
                      aria-label="Zoom to fit trajectory"
                      disabled={fitPoints.length === 0}
                      onClick={zoomToFit}
                    >
                      <AspectRatio />
                    </IconButton>
                  </span>
                </Tooltip>
                <Tooltip title="Path gradients" disableInteractive>
                  <IconButton
                    aria-label="Path gradients"
                    onClick={(event) => setGradientAnchor(event.currentTarget)}
                  >
                    <Gradient />
                  </IconButton>
                </Tooltip>
                <Menu
                  anchorEl={gradientAnchor}
                  open={gradientAnchor !== null}
                  onClose={() => setGradientAnchor(null)}
                >
                  {(
                    Object.keys(PathGradients) as (keyof typeof PathGradients)[]
                  ).map((key) => (
                    <MenuItem
                      key={key}
                      title={PathGradients[key].description}
                      selected={gradient === key}
                      disabled={key === "LinearVelocity" && !validFloorSpeed}
                      onClick={() => {
                        setGradient(key);
                        setGradientAnchor(null);
                      }}
                    >
                      {PathGradients[key].localizedDescription}
                    </MenuItem>
                  ))}
                </Menu>
                {gradient === "LinearVelocity" && !validFloorSpeed && (
                  <span role="status">
                    Linear velocity gradient requires a valid robot
                    configuration.
                  </span>
                )}
                <Tooltip title="Variables" disableInteractive>
                  <IconButton
                    aria-label="Variables"
                    aria-expanded={variablesOpen}
                    aria-controls="variables-panel"
                    onClick={() => setVariablesOpen((open) => !open)}
                  >
                    {variablesOpen ? <Close /> : <Variable />}
                  </IconButton>
                </Tooltip>
                <Tooltip title="View layers" disableInteractive>
                  <IconButton
                    aria-label="View layers"
                    aria-expanded={layersOpen}
                    onClick={() => setLayersOpen((open) => !open)}
                  >
                    {layersOpen ? <Close /> : <Visibility />}
                  </IconButton>
                </Tooltip>
                {layersOpen && (
                  <ToggleButtonGroup
                    orientation="vertical"
                    aria-label="View layers"
                    sx={{ paddingTop: "8px" }}
                  >
                    {(
                      [
                        ["field", "Field", <SquareOutlined />],
                        ["grid", "Grid", <Grid4x4 />],
                        ["trajectory", "Trajectory", <Route />],
                        ["samples", "Samples", <ScatterPlot />],
                        ["focus", "Focus", <FilterCenterFocus />],
                        [
                          "waypoints",
                          "Waypoints",
                          WaypointData.FullWaypoint.icon
                        ],
                        ["flipped", "Flipped trajectory", <Flip />]
                      ] as const
                    ).map(([key, label, icon]) => (
                      <Tooltip
                        key={key}
                        title={label}
                        placement="left"
                        disableInteractive
                      >
                        <ToggleButton
                          value={key}
                          aria-label={label}
                          selected={layers[key]}
                          onChange={() => {
                            const checked = !layers[key];
                            if (key === "flipped") {
                              localStorage.setItem(
                                LocalStorageKeys.FLIPPED_TRAJECTORY,
                                String(checked)
                              );
                            }
                            setLayers((current) => ({
                              ...current,
                              [key]: checked
                            }));
                          }}
                          sx={{
                            color: "var(--accent-purple)",
                            "&.Mui-selected": { color: "var(--select-yellow)" }
                          }}
                        >
                          {icon}
                        </ToggleButton>
                      </Tooltip>
                    ))}
                  </ToggleButtonGroup>
                )}
              </div>
              {layers.focus && pointCount >= 2 && activeId && (
                <div
                  className={viewStyles.WaypointVisibilityPanel}
                  style={{
                    width: `min(80%, max(300px, calc(${pointCount} * 3ch + 8ch)))`
                  }}
                >
                  <div style={{ marginInline: "4ch" }}>
                    <Slider
                      aria-label="Visible waypoint range"
                      getAriaLabel={(index) =>
                        index === 0
                          ? "Visible waypoint start"
                          : "Visible waypoint end"
                      }
                      min={0}
                      max={pointCount - 1}
                      step={null}
                      marks={trajectory?.params.waypoints.map((_, index) => ({
                        value: index,
                        label: index + 1
                      }))}
                      value={[visibleStart, visibleEnd]}
                      onChange={(_event, value) => {
                        if (!Array.isArray(value)) return;
                        setVisibleRanges((current) => ({
                          ...current,
                          [activeId]: [value[0], value[1]]
                        }));
                      }}
                    />
                  </div>
                </div>
              )}
              {activeId && selected && (
                <WaypointEditor
                  key={selected.uuid}
                  document={document}
                  trajectoryId={activeId}
                  waypointId={selected.uuid}
                  onDraftChange={setDraft}
                />
              )}
              {activeId && constraintId && (
                <ConstraintEditor
                  key={constraintId}
                  document={document}
                  trajectoryId={activeId}
                  constraintId={constraintId}
                  onDraftChange={(field, source) => {
                    const data = document.trajectories
                      .get(activeId)
                      ?.document.params.constraints.find(
                        (item) => item.uuid === constraintId
                      )?.data;
                    const committed =
                      field === "target"
                        ? data?.type === "PointAt"
                          ? data.target.exp
                          : undefined
                        : data?.type === "PointAt" || data?.type === "Heading"
                          ? data.heading.exp
                          : undefined;
                    setConstraintDraft((current) => ({
                      ...(current?.id === constraintId
                        ? current
                        : { id: constraintId }),
                      [field]: source === committed ? undefined : source
                    }));
                  }}
                />
              )}
              {activeId && markerId && (
                <EventMarkerEditor
                  key={markerId}
                  document={document}
                  trajectoryId={activeId}
                  markerId={markerId}
                />
              )}
              {trajectory?.output && activeId && !running[activeId] && (
                <TrajectoryFreshness
                  document={document}
                  trajectoryId={activeId}
                />
              )}
              {trajectory && activeId && (
                <Button
                  variant="contained"
                  style={{ position: "absolute", bottom: 16, right: 16 }}
                  disabled={
                    !running[activeId] && trajectory.params.waypoints.length < 2
                  }
                  onClick={() => {
                    const work = running[activeId]
                      ? expression.generator?.cancel(activeId)
                      : generate(activeId);
                    void work?.catch((error: unknown) =>
                      toast.error(errorText(error))
                    );
                  }}
                >
                  {running[activeId] ? <Close /> : <ShapeLine />}
                  {running[activeId] ? "Cancel" : "Generate"}
                </Button>
              )}
            </div>
            <div
              style={{
                flex: "0 0 2rem",
                display: "flex",
                alignItems: "center",
                gap: 10,
                paddingInline: 10,
                boxSizing: "border-box",
                minWidth: 0,
                color: "white",
                background: "var(--background-dark-gray)",
                borderTop: "thin solid var(--divider-gray)"
              }}
            >
              {storedSamples.length > 1 && (
                <>
                  <IconButton
                    aria-label={
                      playing ? "Pause Path Animation" : "Play Path Animation"
                    }
                    onClick={() => {
                      if (!playing && animationTime >= duration)
                        setAnimationTime(0);
                      setPlaying(!playing);
                    }}
                  >
                    {playing ? <Pause /> : <PlayArrow />}
                  </IconButton>
                  <Slider
                    aria-label="Path animation time"
                    min={0}
                    max={duration || 1}
                    step={0.01}
                    value={Math.min(animationTime, duration)}
                    valueLabelDisplay="auto"
                    valueLabelFormat={(value) => value.toFixed(2)}
                    marks={[
                      ...(trajectory?.snapshot?.waypoints.flatMap(
                        (point, index, points) => {
                          const time = trajectory.output?.waypoints[index];
                          if (
                            !point.fixTranslation ||
                            time === undefined ||
                            !Number.isFinite(time) ||
                            time < 0 ||
                            time > duration
                          )
                            return [];
                          const color =
                            index === 0
                              ? "green"
                              : index === points.length - 1
                                ? "red"
                                : "white";
                          return [
                            {
                              value: time,
                              label: (
                                <Tooltip
                                  title={String(index + 1)}
                                  key={point.uuid}
                                  disableInteractive
                                >
                                  <span
                                    style={{ color }}
                                    aria-label={`Waypoint ${index + 1} time`}
                                  >
                                    {waypointTool(point).icon}
                                  </span>
                                </Tooltip>
                              )
                            }
                          ];
                        }
                      ) ?? []),
                      ...playbackMarkers.map(({ marker, time }) => ({
                        value: time,
                        label: (
                          <Tooltip
                            title={marker.name}
                            key={marker.uuid}
                            disableInteractive
                          >
                            <span>
                              <Room
                                fontSize="large"
                                htmlColor={
                                  markerId === marker.uuid
                                    ? "var(--select-yellow)"
                                    : "white"
                                }
                                stroke="black"
                                strokeWidth="0.5"
                                style={{
                                  transform: "translateY(calc(-3px - 50%))"
                                }}
                              />
                            </span>
                          </Tooltip>
                        )
                      }))
                    ]}
                    sx={{
                      flexGrow: 1,
                      width: "2px",
                      minWidth: 0,
                      marginInline: "10px",
                      ".MuiSlider-track, .MuiSlider-thumb": {
                        transition: "unset",
                        WebkitTransition: "unset"
                      },
                      ".MuiSlider-thumb": {
                        width: "24px",
                        height: "24px",
                        zIndex: 2,
                        ":hover,:active": { width: "24px", height: "24px" }
                      },
                      ".MuiSlider-mark": { display: "none" },
                      ".MuiSlider-markLabel": {
                        top: "unset",
                        transform: "translateX(-50%) translateY(-10px)",
                        zIndex: 1
                      }
                    }}
                    onChange={(_, value) => {
                      if (typeof value === "number") {
                        setPlaying(false);
                        setAnimationTime(value);
                      }
                    }}
                  />
                  <span style={{ flexShrink: 0, whiteSpace: "nowrap" }}>
                    {`${animationTime.toFixed(1)} s / ${duration.toFixed(1)} s`}
                  </span>
                </>
              )}
            </div>
          </div>
          {variablesOpen && (
            <aside
              id="variables-panel"
              aria-label="Variables document"
              style={{
                width: "min(560px, 55vw)",
                minWidth: 0,
                overflow: "auto",
                borderLeft: "thin solid var(--divider-gray)",
                background: "var(--background-light-gray)"
              }}
            >
              <VariablesEditor
                document={document}
                configError={robotConfigError}
                hasPreviousConfig={robotConfig !== undefined}
              />
            </aside>
          )}
        </div>
      </div>
    </div>
  );
});

export default function DocumentWorkspace() {
  const [document] = useState(() => createProjectDocument(freshDocument()));
  const [session] = useState(() => new ProjectSession(document, Commands));
  const requestedHandled = useRef(false);
  return (
    <ExpressionProvider document={document}>
      <Workspace
        document={document}
        session={session}
        requestedHandled={requestedHandled}
      />
    </ExpressionProvider>
  );
}
