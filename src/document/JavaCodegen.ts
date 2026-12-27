import {
  parseDeclarationDocument,
  type DeclarationNode
} from "@choreo/expression-language";
import type {
  ExpressionLanguageClient,
  ScalarDimension
} from "@choreo/expression-lsp";
import type {
  CodeGenConfig,
  TrajectoryFile,
  WpiPose2D
} from "@choreo/document";

type PathInput = { document: TrajectoryFile; fresh: boolean | null };
export type JavaFiles = { files: Record<string, string>; warnings: string[] };

const keywords = new Set(
  "abstract assert boolean break byte case catch char class const continue default do double else enum extends final finally float for goto if implements import instanceof int interface long native new package private protected public return short static strictfp super switch synchronized this throw throws transient try void volatile while true false null _ var yield record sealed permits non-sealed".split(
    " "
  )
);

function identifier(name: string): string {
  let result = name.replace(/[^A-Za-z0-9_$]/g, "_");
  if (!result || !/^[A-Za-z_$]/.test(result)) result = `_${result}`;
  if (keywords.has(result)) result += "_";
  return result;
}

function packageName(config: CodeGenConfig): string {
  const parts: string[] = [];
  for (const part of config.root.split(/[\\/]+/)) {
    if (!part || part === ".") continue;
    if (part === ".." && parts.length > 0 && parts.at(-1) !== "..") {
      parts.pop();
    } else {
      parts.push(part);
    }
  }
  const java = parts.lastIndexOf("java");
  const value =
    config.namespace ?? (java < 0 ? "" : parts.slice(java + 1).join("."));
  if (!value || value.split(".").some((part) => identifier(part) !== part)) {
    throw new Error(
      "Specify a valid Java package or choose a root beneath a java directory."
    );
  }
  return value;
}

export function validateJavaSettings(config: CodeGenConfig): void {
  if (
    !config.root.trim() ||
    config.root !== config.root.trim() ||
    /^(?:[A-Za-z]:|[/\\])/.test(config.root)
  ) {
    throw new Error("The Java output root must be a nonempty relative path.");
  }
  packageName(config);
}

function record(value: unknown): Record<string, unknown> {
  if (!value || typeof value !== "object" || Array.isArray(value)) {
    throw new Error("Invalid evaluated geometry");
  }
  return value as Record<string, unknown>;
}

function number(value: unknown): string {
  if (typeof value !== "number" || !Number.isFinite(value)) {
    throw new Error("Code generation requires finite numeric values");
  }
  return String(value);
}

function translation(value: unknown): string {
  const point = record(value);
  return `new Translation2d(${number(point.x)}, ${number(point.y)})`;
}

function rotation(value: unknown): string {
  return `Rotation2d.fromRadians(${number(record(value).radians)})`;
}

function pose(value: unknown): string {
  const item = record(value);
  return `new Pose2d(${translation(item.translation)}, ${rotation(item.rotation)})`;
}

function unit(dimension: ScalarDimension | undefined): [string, string] | null {
  const signature = Object.entries(dimension ?? {})
    .filter(([, exponent]) => exponent !== 0)
    .sort(([a], [b]) => a.localeCompare(b))
    .map(([name, exponent]) => `${name}:${exponent}`)
    .join(",");
  const units: Record<string, [string, string]> = {
    "meter:1": ["Distance", "Meters"],
    "meter:1,second:-1": ["LinearVelocity", "MetersPerSecond"],
    "meter:1,second:-2": ["LinearAcceleration", "MetersPerSecondPerSecond"],
    "radian:1": ["Angle", "Radians"],
    "radian:1,second:-1": ["AngularVelocity", "RadiansPerSecond"],
    "radian:1,second:-2": ["AngularAcceleration", "RadiansPerSecondPerSecond"],
    "second:1": ["Time", "Seconds"],
    "kilogram:1": ["Mass", "Kilograms"],
    "kilogram:1,meter:2,second:-2": ["Torque", "NewtonMeters"],
    "kilogram:1,meter:2": ["MomentOfInertia", "KilogramSquareMeters"],
    "ampere:1": ["Current", "Amps"]
  };
  return units[signature] ?? null;
}

function valueCode(
  name: string,
  preview: { type: string; value: unknown; dimension?: ScalarDimension },
  warnings: string[]
): [string, string] {
  const value = preview.value;
  switch (preview.type) {
    case "Quantity": {
      const measure = unit(preview.dimension);
      if (measure)
        return [measure[0], `Units.${measure[1]}.of(${number(value)})`];
      if (
        Object.values(preview.dimension ?? {}).some(
          (exponent) => exponent !== 0
        )
      ) {
        warnings.push(`${name}: no Java unit type; emitted as an SI double.`);
      }
      return ["double", number(value)];
    }
    case "Translation":
      return ["Translation2d", translation(value)];
    case "Rotation":
      return ["Rotation2d", rotation(value)];
    case "Pose":
      return ["Pose2d", pose(value)];
    case "Transform": {
      const transform = record(value);
      return [
        "Transform2d",
        `new Transform2d(${translation(transform.translation)}, ${rotation(transform.rotation)})`
      ];
    }
    case "Polygon": {
      const vertices = record(value).vertices;
      if (!Array.isArray(vertices)) throw new Error(`Invalid polygon: ${name}`);
      return [
        "List<Translation2d>",
        `List.of(${vertices.map(translation).join(", ")})`
      ];
    }
    case "Rectangle": {
      const rectangle = record(value);
      return [
        "Rectangle2d",
        `new Rectangle2d(${pose(rectangle.center)}, ${number(rectangle.xWidth)}, ${number(rectangle.yWidth)})`
      ];
    }
    case "Ellipse": {
      const ellipse = record(value);
      return [
        "Ellipse2d",
        `new Ellipse2d(${pose(ellipse.center)}, ${number(ellipse.xSemiAxis)}, ${number(ellipse.ySemiAxis)})`
      ];
    }
    default:
      throw new Error(
        `Unsupported expression type for ${name}: ${preview.type}`
      );
  }
}

type Scope = {
  fields: string[];
  children: Map<string, Scope>;
  names: Map<string, string>;
};
const variableReserved = [
  "Units",
  "List",
  "Distance",
  "LinearVelocity",
  "LinearAcceleration",
  "Angle",
  "AngularVelocity",
  "AngularAcceleration",
  "Time",
  "Mass",
  "Torque",
  "MomentOfInertia",
  "Current",
  "Translation2d",
  "Rotation2d",
  "Pose2d",
  "Transform2d",
  "Rectangle2d",
  "Ellipse2d"
];

function claim(scope: Scope, original: string): string {
  const name = identifier(original);
  const previous = scope.names.get(name);
  if (previous !== undefined) {
    throw new Error(
      `Java identifier collision: "${previous}" and "${original}" both become "${name}".`
    );
  }
  scope.names.set(name, original);
  return name;
}

function scope(enclosing: string[]): Scope {
  return {
    fields: [],
    children: new Map(),
    names: new Map(
      [...variableReserved, ...enclosing].map((name) => [name, name])
    )
  };
}

function renderScope(node: Scope, indent: string): string {
  const children = [...node.children].map(
    ([name, child]) =>
      `${indent}public static final class ${name} {\n${renderScope(child, `${indent}  `)}\n${indent}}`
  );
  return [...node.fields.map((field) => `${indent}${field}`), ...children].join(
    "\n"
  );
}

async function variablesFile(
  source: string,
  client: Pick<ExpressionLanguageClient, "analyze">,
  signal: AbortSignal,
  ensureCurrent: () => void,
  warnings: string[],
  pkg: string
): Promise<string> {
  const parsed = parseDeclarationDocument(source);
  if (parsed.diagnostics.length)
    throw new Error("Fix the variables document before generating Java.");
  const root = scope(["ChoreoVars"]);
  async function visit(
    nodes: DeclarationNode[],
    target: Scope,
    enclosing: string[]
  ): Promise<void> {
    for (const node of nodes) {
      if (node.kind === "namespace") {
        const name = identifier(node.name);
        let child = target.children.get(name);
        if (!child) {
          claim(target, node.name);
          child = scope([...enclosing, name]);
          target.children.set(name, child);
        } else if (target.names.get(name) !== node.name) {
          throw new Error(`Java namespace collision: ${node.name}`);
        }
        await visit(node.declarations, child, [...enclosing, name]);
      } else {
        if (!node.eligible || !node.name)
          throw new Error("Fix the variables document before generating Java.");
        const field = claim(target, node.name);
        const qualified = [...node.namespace, node.name].join(".");
        const analysis = await client.analyze(qualified, signal);
        ensureCurrent();
        if (analysis.status !== "valid" || !analysis.preview) {
          throw new Error(
            `Cannot evaluate ${qualified}: ${analysis.diagnostic?.message ?? analysis.status}`
          );
        }
        const [type, value] = valueCode(qualified, analysis.preview, warnings);
        target.fields.push(`public static final ${type} ${field} = ${value};`);
      }
    }
  }
  await visit(parsed.declarations, root, ["ChoreoVars"]);
  return `// Generated by Choreo. Do not edit.
package ${pkg};

import java.util.List;
import org.wpilib.math.geometry.*;
import org.wpilib.math.shape.*;
import org.wpilib.units.Units;
import org.wpilib.units.measure.*;

public final class ChoreoVars {
${renderScope(root, "  ")}
}
`;
}

function javaString(value: string): string {
  return JSON.stringify(value).replace(
    /\\u00([0-9a-f]{2})/gi,
    (_, hex: string) => `\\${parseInt(hex, 16).toString(8).padStart(3, "0")}`
  );
}

function trajectoryFile(
  paths: PathInput[],
  config: CodeGenConfig,
  pkg: string,
  warnings: string[]
): string {
  const names = new Map(
    [
      "ALL_TRAJECTORIES",
      "name",
      "segment",
      "totalTimeSecs",
      "initialPoseBlue",
      "endPoseBlue",
      "Map",
      "OptionalInt",
      "Pose2d",
      "Rotation2d",
      "Translation2d",
      "IllegalArgumentException"
    ].map((name) => [name, name])
  );
  const definitions: string[] = [];
  const mappings: string[] = [];
  const add = (
    name: string,
    path: TrajectoryFile,
    index: number | null,
    samples: { time: number; pose: WpiPose2D }[]
  ) => {
    const id = identifier(name);
    const previous = names.get(id);
    if (previous !== undefined)
      throw new Error(
        `Java trajectory identifier collision: "${previous}" and "${name}".`
      );
    names.set(id, name);
    const first = samples[0];
    const last = samples.at(-1);
    if (!first || !last)
      throw new Error(`Trajectory ${path.name} has no samples.`);
    const segment =
      index === null ? "OptionalInt.empty()" : `OptionalInt.of(${index})`;
    definitions.push(
      `  public static final ChoreoTraj ${id} = new ChoreoTraj(${javaString(path.name)}, ${segment}, ${number(last.time - first.time)}, ${pose(first.pose)}, ${pose(last.pose)});`
    );
    mappings.push(`Map.entry(${javaString(name)}, ${id})`);
  };
  for (const { document: path, fresh } of paths) {
    if (!path.output || path.output.trajectory.samples.length === 0) {
      warnings.push(
        `${path.name}: no generated output; omitted from Java metadata.`
      );
      continue;
    }
    if (fresh !== true)
      warnings.push(`${path.name}: generated output may be stale.`);
    const samples = path.output.trajectory.samples;
    const storedSplits = path.output.splits;
    const splits = storedSplits[0] === 0 ? storedSplits : [0, ...storedSplits];
    if (
      splits.some(
        (start, index) =>
          !Number.isInteger(start) ||
          start < 0 ||
          start >= samples.length - 1 ||
          (index > 0 && start <= splits[index - 1])
      )
    ) {
      throw new Error(`Invalid split indices in ${path.name}.`);
    }
    add(path.name, path, null, samples);
    if (splits.length > 1) {
      splits.forEach((start, index) => {
        const end = splits[index + 1] ?? samples.length - 1;
        if (
          !Number.isInteger(start) ||
          !Number.isInteger(end) ||
          start < 0 ||
          end < start ||
          end >= samples.length
        ) {
          throw new Error(`Invalid split indices in ${path.name}.`);
        }
        add(
          `${path.name}$${index}`,
          path,
          index,
          samples.slice(start, end + 1)
        );
      });
    }
  }
  const helpers = config.useChoreoLib
    ? `  public choreo.auto.AutoTrajectory asAutoTraj(choreo.auto.AutoRoutine routine) {
    return segment.isPresent() ? routine.trajectory(name, segment.getAsInt()) : routine.trajectory(name);
  }\n`
    : "";
  return `// Generated by Choreo. Do not edit.
package ${pkg};

import java.util.Map;
import java.util.OptionalInt;
import org.wpilib.math.geometry.*;

public record ChoreoTraj(String name, OptionalInt segment, double totalTimeSecs, Pose2d initialPoseBlue, Pose2d endPoseBlue) {
${definitions.join("\n")}
  public static final Map<String, ChoreoTraj> ALL_TRAJECTORIES = Map.ofEntries(${mappings.join(", ")});
  public ChoreoTraj segment(int index) {
    ChoreoTraj result = ALL_TRAJECTORIES.get(name + "$" + index);
    if (result == null) throw new IllegalArgumentException("No such segment: " + name + "$" + index);
    return result;
  }
${helpers}}
`;
}

export async function generateJavaFiles(
  config: CodeGenConfig,
  source: string,
  paths: PathInput[],
  client: Pick<ExpressionLanguageClient, "analyze"> | null,
  signal: AbortSignal,
  ensureCurrent: () => void
): Promise<JavaFiles> {
  if (config.language !== "Java")
    throw new Error(`${config.language} code generation is not supported.`);
  validateJavaSettings(config);
  const pkg = packageName(config);
  const warnings: string[] = [];
  const files: Record<string, string> = {};
  if (config.genVars) {
    if (!client) throw new Error("Expression service unavailable.");
    files["ChoreoVars.java"] = await variablesFile(
      source,
      client,
      signal,
      ensureCurrent,
      warnings,
      pkg
    );
  }
  if (config.genTrajData) {
    files["ChoreoTraj.java"] = trajectoryFile(paths, config, pkg, warnings);
  }
  return { files, warnings };
}
