import type {
  ExpressionAnalysis,
  GeometryComponentEdit,
  GeometryHandles,
  ScalarDimension
} from "@choreo/expression-types";
import {
  isDimensionBaseUnit,
  isGeometryComponentId,
  isGeometryRepresentation,
  isGeometryType,
  utf8ByteOffsetToUtf16
} from "@choreo/expression-types";
import type {
  ExpressionCatalog,
  ExpressionType
} from "@choreo/expression-language";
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

/** Variable definition evaluated by the expression service. */
export interface ExpressionVariableDefinition {
  /** Stable identifier returned in dependency lists. */
  id: string;
  /** Variable name within its namespace. */
  name: string;
  /** Initializer evaluated by the service. */
  expression: string;
  /** Optional namespace containing the variable. */
  namespacePath?: string;
}

/** A document diagnostic, with UTF-16 offsets into the submitted source. */
export interface VariableDocumentDiagnostic {
  message: string;
  start: number;
  end: number;
}

/** Declared variable types and optional dimensions keyed by qualified name. */
export type ExpressionDeclarations = Record<
  string,
  { type: string; dimension?: ScalarDimension }
>;
const REQUEST_TIMEOUT_MS = 10000;
const MAX_GEOMETRY_HANDLES = 256;
/**
 * Checks whether a value is a non-array object.
 * @param value - Value to check.
 * @returns True if the value is an object record.
 */
function object(value: unknown): value is Record<string, unknown> {
  return value !== null && typeof value === "object" && !Array.isArray(value);
}

/**
 * Validates a language-server object.
 * @param value - Untrusted response value.
 * @returns The object record.
 * @throws If the value is not an object record.
 */
function record(value: unknown): Record<string, unknown> {
  if (!object(value)) {
    throw new Error("Invalid language-server object");
  }
  return value;
}

/**
 * Validates a language-server string.
 * @param value - Untrusted response value.
 * @returns The string.
 * @throws If the value is not a string.
 */
function string(value: unknown): string {
  if (typeof value !== "string") {
    throw new Error("Invalid language-server string");
  }
  return value;
}

/**
 * Validates a nonnegative integer received from the language server.
 * @param value - Untrusted response value.
 * @returns The validated integer.
 * @throws If the value is not a nonnegative integer.
 */
function integer(value: unknown): number {
  if (typeof value !== "number" || !Number.isInteger(value) || value < 0) {
    throw new Error("Invalid language-server position");
  }
  return value;
}

/**
 * Validates a language-server array.
 * @param value - Untrusted response value.
 * @returns The array.
 * @throws If the value is not an array.
 */
function array(value: unknown): unknown[] {
  if (!Array.isArray(value)) {
    throw new Error("Invalid language-server array");
  }
  return value;
}

/**
 * Validates catalog metadata received from the native service.
 * @param value - Untrusted catalog response.
 * @returns The catalog without evaluated variable values.
 * @throws If any declaration is malformed.
 */
function catalogResult(value: unknown): ExpressionCatalog {
  const result = record(value);
  const types = (input: unknown): Record<string, ExpressionType> =>
    Object.fromEntries(
      Object.entries(record(input)).map(([key, item]) => {
        const source = record(item);
        const type: ExpressionType = { name: string(source.name) };
        if (source.dimension !== undefined) {
          const dimension: ScalarDimension = {};
          for (const [unit, exponent] of Object.entries(
            record(source.dimension)
          )) {
            if (
              !isDimensionBaseUnit(unit) ||
              typeof exponent !== "number" ||
              !Number.isInteger(exponent) ||
              Math.abs(exponent) > 2147483647
            ) {
              throw new Error("Invalid expression catalog dimension");
            }
            dimension[unit] = exponent;
          }
          type.dimension = dimension;
        }
        return [key, type];
      })
    );
  return {
    variables: types(result.variables),
    units: types(result.units),
    types: types(result.types),
    functions: array(result.functions).map((value) => {
      const fn = record(value);
      if (
        typeof fn.variadic !== "boolean" ||
        typeof fn.isMethod !== "boolean"
      ) {
        throw new Error("Invalid expression catalog function");
      }
      return {
        name: string(fn.name),
        returnType: string(fn.returnType),
        parameterTypes: array(fn.parameterTypes).map(string),
        parameterNames: array(fn.parameterNames).map(string),
        variadic: fn.variadic,
        isMethod: fn.isMethod
      };
    })
  };
}

/**
 * Validates and converts an expression analysis response.
 * @param value - Untrusted response value.
 * @returns The validated analysis and any preview or diagnostic.
 * @throws If the response contains an invalid field.
 */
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
        : { offset: integer(diagnostic.offset) }),
      ...(diagnostic.endOffset === undefined
        ? {}
        : { endOffset: integer(diagnostic.endOffset) })
    };
  }
  return analysis;
}

/** WebSocket client for expression service operations. */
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
  private geometryHandles = new Map<string, string>();
  private nextGeometryHandle = 0;
  private variables: ExpressionVariableDefinition[] | null = null;
  private variableDocument: string | null = null;
  private contextQueue: Promise<void> = Promise.resolve();
  private declarations: ExpressionDeclarations | null = null;
  private completionCatalog: Promise<ExpressionCatalog> | null = null;

  /**
   * Creates a client that connects lazily and restores its context on reconnect.
   * @param url - Supplies the WebSocket URL for each connection.
   */
  constructor(private readonly url: () => string) {}

  /**
   * Rejects all pending requests and clears their timeouts.
   * @param error - Failure to report to each pending request.
   * @returns Nothing.
   */
  private fail(error: Error) {
    for (const request of this.pending.values()) {
      clearTimeout(request.timer);
      request.reject(error);
    }
    this.pending.clear();
  }

  private updateContext<T>(update: () => Promise<T>): Promise<T> {
    const operation = this.contextQueue.then(update);
    this.contextQueue = operation.then(
      () => undefined,
      () => undefined
    );
    return operation;
  }

  /**
   * Opens and initializes a connection or reuses the current connection.
   * @returns A promise that resolves after context restoration.
   */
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
          this.geometryHandles.clear();
          this.completionCatalog = null;
        }
      });
    });
    socket.addEventListener("message", (event) => {
      if (this.socket !== socket) {
        return;
      }
      try {
        const message = record(JSON.parse(string(event.data)));
        if (message.method === "window/logMessage") {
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
        await this.request("initialize", {});
        this.notify("initialized", {});
        if (this.variables !== null) {
          await this.request("expression/setVariables", {
            variables: this.variables
          });
        }
        if (this.variableDocument !== null) {
          const restored = record(
            await this.request("expression/setVariableDocument", {
              source: this.variableDocument
            })
          );
          if (array(restored.diagnostics).length !== 0) {
            throw new Error(
              "The published variable document could not be restored"
            );
          }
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

  /**
   * Sends a JSON-RPC notification on the current connection.
   * @param method - Notification method.
   * @param params - Notification parameters.
   * @returns Nothing.
   * @throws If the connection is not open.
   */
  private notify(method: string, params: unknown) {
    if (this.socket?.readyState !== WebSocket.OPEN) {
      throw new Error("Expression language server is not connected");
    }
    this.socket.send(JSON.stringify({ jsonrpc: "2.0", method, params }));
  }

  /**
   * Sends a JSON-RPC request and tracks its response and timeout.
   * @param method - Request method.
   * @param params - Request parameters.
   * @returns A promise for the unvalidated response value.
   */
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

  /**
   * Closes the connection and rejects outstanding requests.
   * @returns Nothing.
   */
  dispose() {
    this.fail(new Error("Expression language-server client stopped"));
    this.socket?.close();
    this.geometryHandles.clear();
    this.completionCatalog = null;
    this.ready = null;
    this.socket = null;
  }

  /**
   * Replaces the evaluated variable context and invalidates geometry handles.
   * Successful settings are restored on reconnect.
   * @param variables - Variable definitions to evaluate.
   * @param signal - Abort signal checked before and after the request.
   * @returns A promise that resolves when the context is updated.
   */
  async setVariables(
    variables: ExpressionVariableDefinition[],
    signal: AbortSignal
  ): Promise<void> {
    const snapshot = variables.map((variable) => ({ ...variable }));
    return this.updateContext(async () => {
      await this.connect();
      signal.throwIfAborted();
      await this.request("expression/setVariables", { variables: snapshot });
      this.completionCatalog = null;
      this.geometryHandles.clear();
      this.variables = snapshot;
      this.variableDocument = null;
      this.declarations = null;
      signal.throwIfAborted();
    });
  }

  /**
   * Publishes a variable document only when it has no diagnostics.
   * Requests are serialized so older drafts cannot replace newer ones.
   */
  async setVariableDocument(
    source: string,
    signal: AbortSignal
  ): Promise<VariableDocumentDiagnostic[]> {
    return this.updateContext(async () => {
      await this.connect();
      signal.throwIfAborted();
      const result = record(
        await this.request("expression/setVariableDocument", { source })
      );
      const diagnostics = array(result.diagnostics).map((value) => {
        const diagnostic = record(value);
        const start = utf8ByteOffsetToUtf16(source, integer(diagnostic.start));
        const end = utf8ByteOffsetToUtf16(source, integer(diagnostic.end));
        if (start === undefined || end === undefined || end < start) {
          throw new Error("Invalid variable document diagnostic range");
        }
        return { message: string(diagnostic.message), start, end };
      });
      if (diagnostics.length === 0) {
        this.completionCatalog = null;
        this.geometryHandles.clear();
        this.variables = null;
        this.variableDocument = source;
        this.declarations = null;
      }
      signal.throwIfAborted();
      return diagnostics;
    });
  }

  /**
   * Sends a namespaced extension request after earlier context changes finish.
   * Extension handlers must not modify the generic expression context.
   */
  async requestExtension(
    method: string,
    params: unknown,
    signal: AbortSignal
  ): Promise<unknown> {
    if (
      !method.includes("/") ||
      method.startsWith("expression/") ||
      method.startsWith("$/")
    ) {
      throw new Error("Invalid extension method");
    }
    return this.updateContext(async () => {
      await this.connect();
      signal.throwIfAborted();
      const result = await this.request(method, params);
      signal.throwIfAborted();
      return result;
    });
  }

  /**
   * Replaces completion declarations without evaluating variable initializers.
   * Successful settings are restored on reconnect.
   * @param variables - Variable declarations keyed by qualified name.
   * @param signal - Abort signal checked before and after the request.
   * @returns A promise that resolves when declarations are updated.
   */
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
    return this.updateContext(async () => {
      await this.connect();
      signal.throwIfAborted();
      await this.request("expression/setDeclarations", { variables: snapshot });
      this.completionCatalog = null;
      this.declarations = snapshot;
      signal.throwIfAborted();
    });
  }

  /**
   * Retrieves declaration metadata once per connection and context.
   * @param signal - Abort signal checked before and after the request.
   * @returns Validated metadata for local expression editing.
   */
  async getCatalog(signal: AbortSignal): Promise<ExpressionCatalog> {
    await this.connect();
    signal.throwIfAborted();
    if (!this.completionCatalog) {
      const pending = this.request("expression/catalog", {}).then(
        catalogResult
      );
      this.completionCatalog = pending;
      pending.catch(() => {
        if (this.completionCatalog === pending) this.completionCatalog = null;
      });
    }
    const pending = this.completionCatalog;
    const catalog = await pending;
    signal.throwIfAborted();
    if (pending !== this.completionCatalog) return this.getCatalog(signal);
    return catalog;
  }

  /**
   * Evaluates a draft expression in the current variable context.
   * @param expression - Draft expression text.
   * @param signal - Abort signal checked before and after the request.
   * @returns A promise for the validated analysis.
   */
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

  /**
   * Maps a server handle to a client-local identifier, evicting at capacity.
   * @param serverId - Untrusted handle identifier from the server.
   * @returns The client-local handle identifier.
   */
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

  /**
   * Analyzes geometry components and records a connection-bound edit handle.
   * Callers must verify source and context freshness before applying edits.
   * @param expression - Geometry expression to analyze.
   * @param signal - Abort signal checked before and after the request.
   * @returns A promise for validated geometry and its client-local handle.
   */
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
    const rectanglePolygon =
      type === "Polygon" &&
      (representation === "polygon-rectangle" ||
        representation === "rectangle-corners");
    if (
      !isGeometryType(type) ||
      !isGeometryRepresentation(representation) ||
      (representation === "circle" && type !== "Ellipse") ||
      (regularPolygon && type !== "Polygon") ||
      (representation === "polygon-rectangle" && type !== "Polygon") ||
      (representation === "rectangle-corners" &&
        type !== "Rectangle" &&
        type !== "Polygon")
    ) {
      throw new Error("Invalid geometry type or representation");
    }
    const ids = new Set<string>(components.map((component) => component.id));
    let required: string[];
    switch (type) {
      case "Polygon":
        required = rectanglePolygon
          ? ["center.x", "center.y", "center.heading", "size.x", "size.y"]
          : regularPolygon
            ? [
                "center.x",
                "center.y",
                "center.heading",
                "radius",
                "vertexCount"
              ]
            : [];
        if (rectanglePolygon && representation === "rectangle-corners") {
          required.push(
            "corner.0.x",
            "corner.0.y",
            "corner.0.heading",
            "corner.1.x",
            "corner.1.y"
          );
        }
        break;
      case "Rotation":
        required = ["heading"];
        break;
      case "Translation":
        required = ["x", "y"];
        break;
      case "Pose":
      case "Transform":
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
          required.push(
            "corner.0.x",
            "corner.0.y",
            "corner.0.heading",
            "corner.1.x",
            "corner.1.y"
          );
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
      ((type !== "Polygon" || regularPolygon || rectanglePolygon) &&
        components.length !== required.length) ||
      (type === "Polygon" &&
        !regularPolygon &&
        !rectanglePolygon &&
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
    if (rectanglePolygon && result.canInsertVertex) {
      throw new Error("Invalid rectangle polygon geometry");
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

  /**
   * Inserts a vertex at the analyzed midpoint of a polygon edge.
   * @param handleId - Client-local handle for the analyzed expression.
   * @param edgeIndex - Zero-based edge index, including the closing edge.
   * @param signal - Abort signal checked before and after the request.
   * @returns A promise for the rewritten expression.
   */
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

  /**
   * Removes a vertex from an analyzed inline polygon.
   * @param handleId - Client-local handle for the analyzed expression.
   * @param vertexIndex - Zero-based vertex index.
   * @param signal - Abort signal checked before and after the request.
   * @returns A promise for the rewritten expression.
   */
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

  /**
   * Rewrites selected components of an analyzed geometry expression.
   * @param handleId - Client-local handle for the analyzed expression.
   * @param edits - Requested component values in meters or radians.
   * @param signal - Abort signal checked before and after the request.
   * @returns A promise for the rewritten expression.
   */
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

  /**
   * Sends a geometry rewrite using a current connection-bound handle.
   * @param method - Geometry rewrite request method.
   * @param handleId - Client-local handle identifier.
   * @param params - Rewrite-specific request parameters.
   * @param signal - Abort signal checked before and after the request.
   * @returns A promise for the rewritten expression.
   * @throws If the handle is stale or unknown.
   */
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
}
