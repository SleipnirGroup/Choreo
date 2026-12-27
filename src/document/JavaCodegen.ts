import { invoke } from "@tauri-apps/api/core";
import {
  parseDeclarationDocument,
  type DeclarationNode
} from "@choreo/expression-language";
import type { ExpressionLanguageClient } from "@choreo/expression-lsp";
import type { CodeGenConfig, TrajectoryFile } from "@choreo/document";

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

export function validateJavaSettings(config: CodeGenConfig): void {
  if (
    !config.root.trim() ||
    config.root !== config.root.trim() ||
    /^(?:[A-Za-z]:|[/\\])/.test(config.root)
  ) {
    throw new Error("The Java output root must be a nonempty relative path.");
  }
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
  const declarations: (
    | { kind: "namespace"; path: string }
    | { kind: "variable"; name: string; namespace: string; preview: unknown }
  )[] = [];
  if (config.genVars) {
    if (!client) throw new Error("Expression service unavailable.");
    const expression = client;
    const parsed = parseDeclarationDocument(source);
    if (parsed.diagnostics.length)
      throw new Error("Fix the variables document before generating Java.");
    async function visit(
      nodes: DeclarationNode[],
      enclosing: string[]
    ): Promise<void> {
      for (const node of nodes) {
        if (node.kind === "namespace") {
          const path = [...enclosing, node.name];
          declarations.push({ kind: "namespace", path: path.join(".") });
          await visit(node.declarations, path);
        } else {
          if (!node.eligible || !node.name)
            throw new Error(
              "Fix the variables document before generating Java."
            );
          const qualified = [...node.namespace, node.name].join(".");
          const analysis = await expression.analyze(qualified, signal);
          ensureCurrent();
          if (analysis.status !== "valid" || !analysis.preview) {
            throw new Error(
              `Cannot evaluate ${qualified}: ${analysis.diagnostic?.message ?? analysis.status}`
            );
          }
          declarations.push({
            kind: "variable",
            name: node.name,
            namespace: node.namespace.join("."),
            preview: analysis.preview
          });
        }
      }
    }
    await visit(parsed.declarations, []);
  }
  const result = await invoke<JavaFiles>("render_v4_java", {
    config,
    paths,
    declarations
  });
  ensureCurrent();
  return result;
}
