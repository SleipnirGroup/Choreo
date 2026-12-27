import {
  createContext,
  useContext,
  useEffect,
  useState,
  type ReactNode
} from "react";
import { Divider } from "@mui/material";
import { observer } from "mobx-react";
import type { RobotConfig } from "@choreo/document";
import { useExpressions } from "../../../document/ExpressionContext";

type RobotConfigDocument = {
  readonly sessionRevision: number;
  readonly variablesRevision: number;
};

type Evaluation = {
  session: number;
  revision: number;
  config: RobotConfig;
};

function format(value: number, unit = "") {
  return `${Number(value.toPrecision(5))}${unit ? ` ${unit}` : ""}`;
}

function polygon(vertices: { x: number; y: number }[]) {
  return vertices.map(({ x, y }) => `(${format(x)}, ${format(y)})`).join(", ");
}

export function useRobotConfig(document: RobotConfigDocument) {
  const expression = useExpressions();
  const client = expression.documentClient;
  const session = document.sessionRevision;
  const revision = document.variablesRevision;
  const [evaluation, setEvaluation] = useState<Evaluation | null>(null);
  const [failure, setFailure] = useState<{
    session: number;
    revision: number;
    message: string;
  } | null>(null);

  useEffect(() => {
    if (!client || !expression.published) return;
    const abort = new AbortController();
    void client.evaluateConfig(abort.signal).then(
      (config) => {
        if (
          !abort.signal.aborted &&
          document.sessionRevision === session &&
          document.variablesRevision === revision
        ) {
          setEvaluation({ session, revision, config });
          setFailure(null);
        }
      },
      (error: unknown) => {
        if (
          !abort.signal.aborted &&
          document.sessionRevision === session &&
          document.variablesRevision === revision
        ) {
          setFailure({
            session,
            revision,
            message: error instanceof Error ? error.message : String(error)
          });
        }
      }
    );
    return () => abort.abort();
  }, [client, document, expression.published, revision, session]);

  const previous = evaluation?.session === session ? evaluation : null;
  const error =
    failure?.session === session && failure.revision === revision
      ? failure.message
      : null;
  const current =
    expression.published && previous?.revision === revision && !error
      ? previous
      : null;
  const config = (current ?? previous)?.config;
  return {
    config,
    current: Boolean(current),
    error,
    updating: expression.updating,
    published: expression.published
  };
}

const RobotConfigContext = createContext<ReturnType<
  typeof useRobotConfig
> | null>(null);

export const RobotConfigProvider = observer(function RobotConfigProvider({
  document,
  children
}: {
  document: RobotConfigDocument;
  children: ReactNode;
}) {
  const config = useRobotConfig(document);
  return (
    <RobotConfigContext.Provider value={config}>
      {children}
    </RobotConfigContext.Provider>
  );
});

export function useEvaluatedRobotConfig() {
  const config = useContext(RobotConfigContext);
  if (!config) throw new Error("Missing robot configuration provider");
  return config;
}

export default observer(function RobotConfigSummary({
  state
}: {
  state: ReturnType<typeof useRobotConfig>;
}) {
  const { config, current, error, updating, published } = state;
  return (
    <section aria-label="Robot configuration summary" style={{ marginTop: 24 }}>
      <Divider sx={{ color: "gray", marginBottom: 2 }}>
        ROBOT CONFIGURATION (READ ONLY)
      </Divider>
      {error && (
        <div role="alert">Could not evaluate robot config: {error}</div>
      )}
      {!current && config && (
        <div role="status">Showing the previous valid robot configuration.</div>
      )}
      {!config && !error && (
        <div role="status">
          {updating || published
            ? "Evaluating robot configuration..."
            : "Fix the variables document to evaluate robot configuration."}
        </div>
      )}
      {config && (
        <div
          style={{
            display: "grid",
            gridTemplateColumns: "repeat(auto-fit, minmax(220px, 1fr))",
            gap: 16,
            marginTop: 16
          }}
        >
          <div>
            <Divider sx={{ color: "gray" }}>DIMENSIONS</Divider>
            <div>Mass: {format(config.mass, "kg")}</div>
            <div>Moment of inertia: {format(config.inertia, "kg m^2")}</div>
            <div>Wheel radius: {format(config.radius, "m")}</div>
            <div>Coefficient of friction: {format(config.cof)}</div>
            <div>Bumpers (m): {polygon(config.bumpers.vertices)}</div>
          </div>
          <div>
            <Divider sx={{ color: "gray" }}>DRIVE MOTOR</Divider>
            <div>Gearing: {format(config.gearing)}</div>
            <div>Free speed: {format(config.motor.freeSpeed, "rad/s")}</div>
            <div>Stall torque: {format(config.motor.stallTorque, "N m")}</div>
            <div>Torque constant: {format(config.motor.kT, "N m/A")}</div>
            <div>Velocity constant: {format(config.motor.kV, "V s/rad")}</div>
            <div>Supply limit: {format(config.motor.supplyLimit, "A")}</div>
            <div>Stator limit: {format(config.motor.statorLimit, "A")}</div>
          </div>
          <div>
            <Divider sx={{ color: "gray" }}>DRIVE TYPE</Divider>
            <div>{config.driveType}</div>
            {config.driveType === "Differential" && (
              <div>
                Track width: {format(config.differential.trackwidth, "m")}
              </div>
            )}
            {config.driveType === "Swerve" && (
              <div>
                Wheel positions (m): {polygon(config.swerve.positions.vertices)}
              </div>
            )}
            {config.driveType === "Mecanum" && (
              <div>Mecanum generation is not supported.</div>
            )}
          </div>
        </div>
      )}
    </section>
  );
});
