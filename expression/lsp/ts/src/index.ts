import type {
  CompletionItem,
  CompletionRequest,
  CompletionResult,
  ExpressionAnalysis,
  GeometryComponentEdit,
  GeometryHandles,
  ScalarDimension
} from "@choreo/expression-types";
import {
  isDimensionBaseUnit,
  isGeometryComponentId,
  isGeometryRepresentation,
  isGeometryType
} from "@choreo/expression-types";
export type {
  ExpressionAnalysis,
  GeometryComponent,
  GeometryComponentId,
  GeometryComponentEdit,
  GeometryHandles,
  DimensionBaseUnit,
  ScalarDimension
} from "@choreo/expression-types";
export {
  dimensionsEqual,
  isGeometryComponentId,
  parseGeometryComponentId
} from "@choreo/expression-types";

type Position = { line: number; character: number };
export interface ExpressionCompletionRequest extends CompletionRequest {
  expectedType?: string;
  expectedDimension?: ScalarDimension;
}
export interface ExpressionVariableDefinition {
  id: string;
  name: string;
  expression: string;
  namespacePath?: string;
}
export type ExpressionDeclarations = Record<
  string,
  { type: string; dimension?: ScalarDimension }
>;
const REQUEST_TIMEOUT_MS = 10000;
const MAX_GEOMETRY_HANDLES = 256;
const kinds: Record<number, string> = {
  2: "Method",
  3: "Function",
  4: "Constructor",
  6: "Variable",
  11: "Unit"
};

function object(value: unknown): value is Record<string, unknown> {
  return value !== null && typeof value === "object" && !Array.isArray(value);
}

function record(value: unknown): Record<string, unknown> {
  if (!object(value)) {
    throw new Error("Invalid language-server object");
  }
  return value;
}

function string(value: unknown): string {
  if (typeof value !== "string") {
    throw new Error("Invalid language-server string");
  }
  return value;
}

function integer(value: unknown): number {
  if (typeof value !== "number" || !Number.isInteger(value) || value < 0) {
    throw new Error("Invalid language-server position");
  }
  return value;
}

function array(value: unknown): unknown[] {
  if (!Array.isArray(value)) {
    throw new Error("Invalid language-server array");
  }
  return value;
}

function analysisResult(value: unknown): ExpressionAnalysis {
  const result = record(value);
  const status = string(result.status);
  if (status !== "valid" && status !== "incomplete" && status !== "invalid") {
    throw new Error("Invalid expression analysis status");
  }
  const analysis: ExpressionAnalysis = {
    status,
    dependencies: array(result.dependencies).map(string)
  };
  if (result.preview !== undefined) {
    const preview = record(result.preview);
    const dimension: ScalarDimension = {};
    if (preview.dimension !== undefined) {
      for (const [name, exponent] of Object.entries(
        record(preview.dimension)
      )) {
        if (
          !isDimensionBaseUnit(name) ||
          typeof exponent !== "number" ||
          !Number.isInteger(exponent)
        ) {
          throw new Error("Invalid expression analysis dimension");
        }
        dimension[name] = exponent;
      }
    }
    analysis.preview = {
      type: string(preview.type),
      value: preview.value,
      ...(preview.dimension === undefined ? {} : { dimension })
    };
  }
  if (result.diagnostic !== undefined) {
    const diagnostic = record(result.diagnostic);
    const kind = string(diagnostic.kind);
    if (kind !== "incomplete" && kind !== "syntax" && kind !== "evaluation") {
      throw new Error("Invalid expression diagnostic kind");
    }
    analysis.diagnostic = {
      kind,
      message: string(diagnostic.message),
      ...(diagnostic.offset === undefined
        ? {}
        : { offset: integer(diagnostic.offset) })
    };
  }
  return analysis;
}

function positionAt(source: string, offset: number): Position {
  const lines = source.slice(0, offset).split("\n");
  return { line: lines.length - 1, character: lines[lines.length - 1].length };
}

function offsetAt(source: string, value: unknown): number {
  const position = record(value);
  const line = integer(position.line);
  const character = integer(position.character);
  const lines = source.split("\n");
  if (
    line >= lines.length ||
    character > lines[line].replace(/\r$/, "").length
  ) {
    throw new Error("Language-server edit is outside the document");
  }
  return (
    lines.slice(0, line).reduce((offset, text) => offset + text.length + 1, 0) +
    character
  );
}

function decodeSnippet(text: string): {
  text: string;
  cursor: number;
  tabstops: { index: number; start: number; end: number }[];
} {
  let decoded = "";
  let cursor: number | undefined;
  const tabstops: { index: number; start: number; end: number }[] = [];
  for (let index = 0; index < text.length; ) {
    if (text[index] === "\\" && ["$", "}", "\\"].includes(text[index + 1])) {
      decoded += text[index + 1];
      index += 2;
      continue;
    }
    if (text[index] !== "$") {
      decoded += text[index];
      index += 1;
      continue;
    }

    let stopIndex: number | undefined;
    let defaultText: string | undefined;
    let next = index + 1;
    if (text[next] === "{") {
      let end = next + 1;
      while (end < text.length) {
        if (text[end] === "\\") {
          end += 2;
        } else if (text[end] === "}") {
          break;
        } else {
          end += 1;
        }
      }
      if (end < text.length) {
        const content = text.slice(next + 1, end);
        const separator = content.indexOf(":");
        const indexText = separator < 0 ? content : content.slice(0, separator);
        if (/^\d+$/.test(indexText)) {
          stopIndex = Number(indexText);
          defaultText = separator < 0 ? "" : content.slice(separator + 1);
          next = end + 1;
        }
      }
    } else {
      const match = /^\d+/.exec(text.slice(next));
      if (match) {
        stopIndex = Number(match[0]);
        defaultText = "";
        next += match[0].length;
      }
    }

    if (stopIndex === undefined || defaultText === undefined) {
      decoded += text[index];
      index += 1;
      continue;
    }

    const start = decoded.length;
    for (let offset = 0; offset < defaultText.length; offset += 1) {
      if (
        defaultText[offset] === "\\" &&
        ["$", "}", "\\"].includes(defaultText[offset + 1])
      ) {
        decoded += defaultText[offset + 1];
        offset += 1;
      } else {
        decoded += defaultText[offset];
      }
    }
    const end = decoded.length;
    if (stopIndex === 0) {
      cursor = start;
    } else {
      tabstops.push({ index: stopIndex, start, end });
    }
    index = next;
  }

  tabstops.sort(
    (left, right) => left.index - right.index || left.start - right.start
  );
  return { text: decoded, cursor: cursor ?? decoded.length, tabstops };
}

function completionItem(value: unknown, source: string): CompletionItem {
  const item = record(value);
  const edit = record(item.textEdit);
  const range = record(edit.range);
  let text = string(edit.newText);
  let cursor = text.length;
  let tabstops: { index: number; start: number; end: number }[] = [];
  if (item.insertTextFormat === 2) {
    const snippet = decodeSnippet(text);
    text = snippet.text;
    cursor = snippet.cursor;
    tabstops = snippet.tabstops;
  }
  const start = offsetAt(source, range.start);
  const end = offsetAt(source, range.end);
  if (end < start) {
    throw new Error("Language-server edit has a reversed range");
  }
  const documentation = record(item.documentation);
  const description = string(documentation.value);
  const kind = kinds[integer(item.kind)];
  if (!kind) {
    throw new Error("Unsupported language-server completion kind");
  }
  return {
    label: string(item.label),
    kind,
    detail: string(item.detail),
    signatures: description ? description.split("\n") : [],
    edit: {
      start,
      end,
      text,
      cursor: start + cursor,
      ...(tabstops.length > 0 ? { tabstops } : {})
    }
  };
}

export class ExpressionLanguageClient {
  private socket: WebSocket | null = null;
  private ready: Promise<void> | null = null;
  private nextId = 0;
  private pending = new Map<
    number,
    {
      resolve: (value: unknown) => void;
      reject: (error: Error) => void;
      timer: ReturnType<typeof setTimeout>;
    }
  >();
  private documents = new Map<string, number>();
  private geometryHandles = new Map<string, string>();
  private nextGeometryHandle = 0;
  private variables: ExpressionVariableDefinition[] | null = null;
  private declarations: ExpressionDeclarations | null = null;
  private diagnostics = new Map<
    string,
    { version: number; message?: string }
  >();

  constructor(
    private readonly url: () => string,
    private readonly languageId = "expression"
  ) {}

  private fail(error: Error) {
    for (const request of this.pending.values()) {
      clearTimeout(request.timer);
      request.reject(error);
    }
    this.pending.clear();
  }

  private connect(): Promise<void> {
    if (this.ready) {
      return this.ready;
    }
    const socket = new WebSocket(this.url());
    this.socket = socket;
    const opened = new Promise<void>((resolve, reject) => {
      socket.addEventListener("open", () => resolve(), { once: true });
      socket.addEventListener("error", () => {
        const error = new Error("Expression language-server connection failed");
        reject(error);
        if (this.socket === socket) {
          this.fail(error);
        }
      });
      socket.addEventListener("close", () => {
        const error = new Error("Expression language-server connection closed");
        reject(error);
        if (this.socket === socket) {
          this.fail(error);
          this.ready = null;
          this.socket = null;
          this.documents.clear();
          this.diagnostics.clear();
          this.geometryHandles.clear();
        }
      });
    });
    socket.addEventListener("message", (event) => {
      if (this.socket !== socket) {
        return;
      }
      try {
        const message = record(JSON.parse(string(event.data)));
        if (message.method === "textDocument/publishDiagnostics") {
          const params = record(message.params);
          const uri = string(params.uri);
          if (typeof params.version === "number") {
            const first = array(params.diagnostics)[0];
            this.diagnostics.set(uri, {
              version: integer(params.version),
              message:
                first === undefined ? undefined : string(record(first).message)
            });
          } else {
            this.diagnostics.delete(uri);
          }
        } else if (message.method === "window/logMessage") {
          const params = record(message.params);
          if (params.type === 1) {
            throw new Error(string(params.message));
          }
        } else if (typeof message.id === "number") {
          const pending = this.pending.get(message.id);
          if (pending) {
            clearTimeout(pending.timer);
            this.pending.delete(message.id);
            if (message.error !== undefined) {
              pending.reject(new Error(string(record(message.error).message)));
            } else {
              pending.resolve(message.result);
            }
          }
        }
      } catch (error) {
        this.fail(error instanceof Error ? error : new Error(String(error)));
        socket.close();
      }
    });
    this.ready = opened
      .then(async () => {
        await this.request("initialize", {
          processId: null,
          capabilities: {
            general: { positionEncodings: ["utf-16"] },
            textDocument: {
              completion: { completionItem: { snippetSupport: true } }
            }
          }
        });
        this.notify("initialized", {});
        if (this.variables !== null) {
          await this.request("expression/setVariables", {
            variables: this.variables
          });
        }
        if (this.declarations !== null) {
          await this.request("expression/setDeclarations", {
            variables: this.declarations
          });
        }
      })
      .catch((error: unknown) => {
        socket.close();
        throw error;
      });
    return this.ready;
  }

  private notify(method: string, params: unknown) {
    if (this.socket?.readyState !== WebSocket.OPEN) {
      throw new Error("Expression language server is not connected");
    }
    this.socket.send(JSON.stringify({ jsonrpc: "2.0", method, params }));
  }

  private request(method: string, params: unknown): Promise<unknown> {
    const id = ++this.nextId;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`Language-server request timed out: ${method}`));
      }, REQUEST_TIMEOUT_MS);
      this.pending.set(id, { resolve, reject, timer });
      if (this.socket?.readyState !== WebSocket.OPEN) {
        clearTimeout(timer);
        this.pending.delete(id);
        reject(new Error("Expression language server is not connected"));
        return;
      }
      this.socket.send(JSON.stringify({ jsonrpc: "2.0", id, method, params }));
    });
  }

  closeDocument(uri: string) {
    if (this.documents.delete(uri)) {
      this.diagnostics.delete(uri);
      if (this.socket?.readyState === WebSocket.OPEN) {
        this.notify("textDocument/didClose", { textDocument: { uri } });
      }
    }
  }

  dispose() {
    this.fail(new Error("Expression language-server client stopped"));
    this.socket?.close();
    this.documents.clear();
    this.diagnostics.clear();
    this.geometryHandles.clear();
    this.ready = null;
    this.socket = null;
  }

  async setVariables(
    variables: ExpressionVariableDefinition[],
    signal: AbortSignal
  ): Promise<void> {
    const snapshot = variables.map((variable) => ({ ...variable }));
    await this.connect();
    signal.throwIfAborted();
    await this.request("expression/setVariables", { variables: snapshot });
    this.geometryHandles.clear();
    this.variables = snapshot;
    this.declarations = null;
    signal.throwIfAborted();
  }

  async setDeclarations(
    variables: ExpressionDeclarations,
    signal: AbortSignal
  ): Promise<void> {
    const snapshot: ExpressionDeclarations = Object.fromEntries(
      Object.entries(variables).map(([name, value]) => [
        name,
        {
          ...value,
          ...(value.dimension ? { dimension: { ...value.dimension } } : {})
        }
      ])
    );
    await this.connect();
    signal.throwIfAborted();
    await this.request("expression/setDeclarations", { variables: snapshot });
    this.declarations = snapshot;
    signal.throwIfAborted();
  }

  async analyze(
    expression: string,
    signal: AbortSignal
  ): Promise<ExpressionAnalysis> {
    await this.connect();
    signal.throwIfAborted();
    const result = await this.request("expression/analyze", { expression });
    signal.throwIfAborted();
    return analysisResult(result);
  }

  private rememberHandle(serverId: unknown): string {
    const id = string(serverId);
    const handleId = String(++this.nextGeometryHandle);
    if (this.geometryHandles.size >= MAX_GEOMETRY_HANDLES) {
      const oldest = this.geometryHandles.keys().next().value;
      if (oldest !== undefined) {
        this.geometryHandles.delete(oldest);
      }
    }
    this.geometryHandles.set(handleId, id);
    return handleId;
  }

  async analyzeGeometryHandles(
    expression: string,
    signal: AbortSignal
  ): Promise<GeometryHandles> {
    await this.connect();
    signal.throwIfAborted();
    const socket = this.socket;
    const result = record(
      await this.request("expression/analyzeGeometryHandles", { expression })
    );
    signal.throwIfAborted();
    if (!socket || this.socket !== socket) {
      throw new Error("Geometry handle connection changed");
    }
    const components = array(result.components).map((value) => {
      const component = record(value);
      const id = string(component.id);
      if (
        !isGeometryComponentId(id) ||
        typeof component.value !== "number" ||
        !Number.isFinite(component.value) ||
        typeof component.editable !== "boolean"
      ) {
        throw new Error("Invalid geometry handle component");
      }
      return {
        id,
        value: component.value,
        editable: component.editable,
        reason: string(component.reason)
      };
    });
    const type = string(result.type);
    const representation = string(result.representation);
    const regularPolygon =
      representation === "regular-polygon-inscribed-circle" ||
      representation === "regular-polygon-circumscribed-circle";
    if (
      !isGeometryType(type) ||
      !isGeometryRepresentation(representation) ||
      (representation === "circle" && type !== "Ellipse") ||
      (regularPolygon && type !== "Polygon") ||
      (representation === "rectangle-corners" && type !== "Rectangle")
    ) {
      throw new Error("Invalid geometry type or representation");
    }
    const ids = new Set<string>(components.map((component) => component.id));
    let required: string[];
    switch (type) {
      case "Polygon":
        required = regularPolygon
          ? ["center.x", "center.y", "center.heading", "radius", "vertexCount"]
          : [];
        break;
      case "Rotation":
        required = ["heading"];
        break;
      case "Translation":
        required = ["x", "y"];
        break;
      case "Pose":
      case "Transform":
      case "Twist":
        required = ["x", "y", "heading"];
        break;
      case "Rectangle":
        required = [
          "center.x",
          "center.y",
          "center.heading",
          "size.x",
          "size.y"
        ];
        if (representation === "rectangle-corners") {
          required.push("corner.0.x", "corner.0.y", "corner.1.x", "corner.1.y");
        }
        break;
      case "Ellipse":
        required = ["center.x", "center.y", "center.heading"];
        if (representation === "circle") {
          required.push("radius");
        } else {
          required.push("size.x", "size.y");
        }
        break;
    }
    if (
      ids.size !== components.length ||
      required.some((id) => !ids.has(id)) ||
      ((type !== "Polygon" || regularPolygon) &&
        components.length !== required.length) ||
      (type === "Polygon" &&
        !regularPolygon &&
        (components.length % 2 !== 0 ||
          components.some(
            (component, index) =>
              component.id !==
              `vertex.${Math.floor(index / 2)}.${index % 2 === 0 ? "x" : "y"}`
          )))
    ) {
      throw new Error("Invalid geometry component layout");
    }
    if (typeof result.canInsertVertex !== "boolean") {
      throw new Error("Invalid geometry vertex insertion capability");
    }
    if (regularPolygon) {
      const radius = components.find((component) => component.id === "radius")!;
      const count = components.find(
        (component) => component.id === "vertexCount"
      )!;
      if (
        radius.value <= 0 ||
        !Number.isInteger(count.value) ||
        count.value < 3 ||
        count.value > 4096 ||
        result.canInsertVertex
      ) {
        throw new Error("Invalid regular polygon geometry");
      }
    }
    return {
      handleId: this.rememberHandle(result.handleId),
      type,
      representation,
      components,
      canInsertVertex: result.canInsertVertex
    };
  }

  async insertPolygonVertex(
    handleId: string,
    edgeIndex: number,
    signal: AbortSignal
  ): Promise<string> {
    return this.rewriteGeometry(
      "expression/insertPolygonVertex",
      handleId,
      { edgeIndex },
      signal
    );
  }

  async removePolygonVertex(
    handleId: string,
    vertexIndex: number,
    signal: AbortSignal
  ): Promise<string> {
    return this.rewriteGeometry(
      "expression/removePolygonVertex",
      handleId,
      { vertexIndex },
      signal
    );
  }

  async editGeometryHandle(
    handleId: string,
    edits: GeometryComponentEdit[],
    signal: AbortSignal
  ): Promise<string> {
    return this.rewriteGeometry(
      "expression/editGeometryHandle",
      handleId,
      { edits },
      signal
    );
  }

  private async rewriteGeometry(
    method: string,
    handleId: string,
    params: object,
    signal: AbortSignal
  ): Promise<string> {
    await this.connect();
    signal.throwIfAborted();
    const serverHandleId = this.geometryHandles.get(handleId);
    if (serverHandleId === undefined) {
      throw new Error("Geometry handle is stale or unknown");
    }
    const result = record(
      await this.request(method, {
        handleId: serverHandleId,
        ...params
      })
    );
    signal.throwIfAborted();
    return string(result.expression);
  }

  async complete(
    uri: string,
    input: ExpressionCompletionRequest,
    signal: AbortSignal
  ): Promise<CompletionResult> {
    await this.connect();
    signal.throwIfAborted();
    const previous = this.documents.get(uri);
    const version = (previous ?? 0) + 1;
    this.documents.set(uri, version);
    if (previous === undefined) {
      this.notify("textDocument/didOpen", {
        textDocument: {
          uri,
          languageId: this.languageId,
          version,
          text: input.expression
        }
      });
    } else {
      this.notify("textDocument/didChange", {
        textDocument: { uri, version },
        contentChanges: [{ text: input.expression }]
      });
    }
    this.notify("workspace/didChangeConfiguration", {
      settings: {
        uri,
        automaticCompletion: !input.manual,
        expectedType: input.expectedType,
        expectedDimension: input.expectedDimension
      }
    });
    const params = {
      textDocument: { uri },
      position: positionAt(input.expression, input.cursor)
    };
    const [completion, help] = await Promise.all([
      this.request("textDocument/completion", {
        ...params,
        ...(input.manual ? { context: { triggerKind: 1 } } : {})
      }),
      this.request("textDocument/signatureHelp", params)
    ]);
    signal.throwIfAborted();
    const items = array(record(completion).items).map((value) =>
      completionItem(value, input.expression)
    );
    const signatures =
      help === null
        ? []
        : array(record(help).signatures).map((value) => {
            const signature = record(value);
            return {
              label: string(signature.label),
              parameters: array(signature.parameters).map((value) => {
                const label = array(record(value).label);
                const range: [number, number] = [
                  integer(label[0]),
                  integer(label[1])
                ];
                return { label: range };
              })
            };
          });
    const diagnostics = this.diagnostics.get(uri);
    return {
      items,
      signatures,
      activeParameter:
        help === null ? undefined : integer(record(help).activeParameter),
      argumentDiagnostic:
        diagnostics?.version === version ? diagnostics.message : undefined
    };
  }
}
