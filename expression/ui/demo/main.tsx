import { useEffect, useMemo, useRef, useState } from "react";
import { createRoot } from "react-dom/client";
import { flushSync } from "react-dom";
import { ExpressionLanguageClient } from "@choreo/expression-lsp";
import {
  ExpressionInput,
  GeometryHandles,
  VariablesDocumentEditor,
  useVariableDocument,
  type GeometryHandlesProps
} from "@choreo/expression-ui";
import type { GeometryHandles as GeometryHandleAnalysis } from "@choreo/expression-types";
import {
  createExpressionProvider,
  createVariableDocumentCompletionProvider
} from "../../ui-lsp/src/index.ts";
import "./style.css";
import "./editor.css";

const examples = {
  Rectangle: [
    [
      "Rectangle",
      "Pose and size",
      "Rectangle(Pose(3 m, width, 30 deg), 3 m, 2 m)"
    ],
    [
      "Rectangle corners",
      "Pose and opposite corner",
      "Rectangle(Pose(2 m, 1 m, 20 deg), Translation(6 m, 4 m))"
    ],
    ["Rectangle (flat)", "Flat", "Rectangle(4 m, 3 m, 3 m, 2 m)"],
    [
      "Rectangle (flat rotated)",
      "Flat with heading",
      "Rectangle(4 m, 3 m, 30 deg, 3 m, 2 m)"
    ]
  ],
  Ellipse: [
    ["Ellipse", "Pose and radii", "Ellipse(Pose(4 m, 3 m, 30 deg), 2 m, 1 m)"],
    ["Ellipse (flat)", "Flat", "Ellipse(4 m, 3 m, 2 m, 1 m)"],
    [
      "Ellipse (flat rotated)",
      "Flat with heading",
      "Ellipse(4 m, 3 m, 30 deg, 2 m, 1 m)"
    ]
  ],
  Circle: [
    ["Circle", "Center and radius", "Ellipse(Translation(4 m, 3 m), 1.5 m)"],
    ["Circle (flat)", "Flat", "Ellipse(4 m, 3 m, 1.5 m)"]
  ],
  Polygon: [
    [
      "Polygon",
      "Vertices with variable",
      "[Translation(1 m, 1 m), Translation(5 m, width), Translation(3 m, 5 m)]"
    ],
    [
      "Polygon (editable)",
      "Editable vertices",
      "[Translation(2 m, 1 m), Translation(6 m, 1 m), Translation(6 m, 4 m), Translation(2 m, 4 m)]"
    ],
    [
      "Polygon (inscribed circle)",
      "Inscribed circle",
      "Inscribed(Pose(4 m, 3 m, 30 deg), 1.5 m, 6)"
    ],
    [
      "Polygon (circumscribed circle)",
      "Circumscribed circle",
      "Circumscribed(Pose(4 m, 3 m, 30 deg), 1.5 m, 6)"
    ],
    [
      "Polygon (inscribed circle, flat)",
      "Inscribed circle, flat",
      "Inscribed(4 m, 3 m, 30 deg, 1.5 m, 6)"
    ],
    [
      "Polygon (circumscribed circle, flat)",
      "Circumscribed circle, flat",
      "Circumscribed(4 m, 3 m, 30 deg, 1.5 m, 6)"
    ]
  ],
  Pose: [
    ["Pose", "Position and heading", "Pose(3 m, width, 45 deg)"],
    ["Pose (position only)", "Position only", "Pose(3 m, 2 m)"],
    ["Pose (heading only)", "Heading only", "Pose(45 deg)"],
    [
      "Pose (nested)",
      "Nested translation and rotation",
      "Pose(Translation(3 m, 2 m), Rotation(45 deg))"
    ]
  ],
  Translation: [
    ["Translation", "Cartesian", "Translation(3 m, 2 m)"],
    [
      "Translation (variable offset)",
      "Variable offset",
      "Translation(width + 1 m, 2 m)"
    ],
    [
      "Polar translation (locked)",
      "Polar (locked)",
      "Translation(3 m, Rotation(45 deg))"
    ]
  ],
  Rotation: [
    ["Rotation", "Angle", "Rotation(45 deg)"],
    [
      "Rotation (cos/sin, locked)",
      "Cosine and sine (locked)",
      "Rotation(0.707, 0.707)"
    ]
  ],
  Transform: [
    ["Transform", "Translation and heading", "Transform(3 m, 2 m, 45 deg)"],
    [
      "Transform (between poses, locked)",
      "Between poses (locked)",
      "Transform(Pose(1 m, 1 m, 10 deg), Pose(4 m, 2 m, 45 deg))"
    ]
  ],
  Distance: [["Distance", "Variable offset", "width + 1 m"]]
} as const;

/**
 * Converts an unknown failure into a message for the demo.
 * @param error - Error or other rejected value.
 * @returns The error message or string representation of the value.
 */
function message(error: unknown) {
  return error instanceof Error ? error.message : String(error);
}

/**
 * Demonstrates geometry editing against a standalone expression service.
 * @returns The demo interface.
 */
function Demo() {
  const initialUrl =
    new URLSearchParams(location.search).get("service") ??
    "ws://127.0.0.1:5810";
  const [urlInput, setUrlInput] = useState(initialUrl);
  const [url, setUrl] = useState(initialUrl);
  const [connection, setConnection] = useState(0);
  const client = useMemo(
    () => new ExpressionLanguageClient(() => url),
    [url, connection]
  );
  const variables = useVariableDocument(client, {
    initialSource: "width: Length = 2 m;"
  });
  const completionRevision = useRef(-1);
  if (variables.published) completionRevision.current = variables.revision;
  const variableCompletion = useMemo(
    () => createVariableDocumentCompletionProvider(client),
    [client, completionRevision.current]
  );
  const variablesRef = useRef(variables);
  variablesRef.current = variables;
  const fileRequest = useRef(0);
  const [fileError, setFileError] = useState("");
  const ready =
    variables.published ||
    (variables.hasPublished && !variables.updating && !variables.error);
  const editable = ready || (variables.updating && variables.hasPublished);
  const provider = useMemo(
    () => createExpressionProvider({ client }),
    [client, variables.revision, ready]
  );
  const [pending, setPending] = useState(false);
  const [error, setError] = useState("");
  const [geometryError, setGeometryError] = useState("");
  const initialShape = location.pathname.endsWith("/editor.html")
    ? "Pose"
    : "Rectangle";
  const [shape, setShape] = useState<keyof typeof examples>(initialShape);
  const [variant, setVariant] = useState<string>(examples[initialShape][0][0]);
  const [value, setValue] = useState<string>(examples[initialShape][0][2]);
  const [expression, setExpression] = useState(value);
  const expressionRef = useRef(value);
  const [analysis, setAnalysis] = useState<{
    expression: string;
    handles: GeometryHandleAnalysis;
  } | null>(null);
  const analysisRef = useRef(analysis);
  const frame = useRef<SVGGElement | null>(null);
  const context = useMemo(
    () => (ready ? { client, revision: variables.revision } : null),
    [client, variables.revision, ready]
  );
  const contextRef = useRef(context);
  contextRef.current = context;

  /**
   * Updates the draft and invalidates its previous handle analysis.
   * @param next - Replacement draft text.
   * @returns Nothing.
   */
  function changeDraft(next: string) {
    if (expressionRef.current === next) return;
    expressionRef.current = next;
    analysisRef.current = null;
    setExpression(next);
  }

  /**
   * Applies an external expression change to the editor and geometry.
   * @param next - Replacement expression text.
   * @returns Nothing.
   */
  function changeExpression(next: string) {
    changeDraft(next);
    setValue(next);
  }

  useEffect(() => {
    analysisRef.current = null;
    setAnalysis(null);
    setError("");
    setGeometryError("");
    return () => client.dispose();
  }, [client]);

  function changeVariables(source: string, apply = false) {
    if (!apply && source === variables.source) return;
    contextRef.current = null;
    analysisRef.current = null;
    setGeometryError("");
    setError("");
    if (apply) variables.apply(source);
    else variables.update(source);
  }

  async function openVariables(file: File) {
    const request = ++fileRequest.current;
    const revision = variablesRef.current.revision;
    setFileError("");
    try {
      const source = await file.text();
      if (request !== fileRequest.current) return;
      if (variablesRef.current.revision !== revision) {
        throw new Error("The document changed while the file was loading.");
      }
      changeVariables(source);
    } catch (failure) {
      if (request === fileRequest.current) setFileError(message(failure));
    }
  }

  function downloadVariables() {
    const url = URL.createObjectURL(
      new Blob([variables.source], { type: "text/plain;charset=utf-8" })
    );
    const link = document.createElement("a");
    link.href = url;
    link.download = "variables.txt";
    link.click();
    window.setTimeout(() => URL.revokeObjectURL(url), 0);
  }

  useEffect(() => {
    if (!ready) {
      return;
    }
    if (analysisRef.current?.expression === expression) {
      return;
    }
    const controller = new AbortController();
    setGeometryError("");
    const timer = window.setTimeout(() => {
      void client.analyzeGeometryHandles(expression, controller.signal).then(
        (handles) => {
          if (
            !controller.signal.aborted &&
            expressionRef.current === expression &&
            contextRef.current === context
          ) {
            const next = { expression, handles };
            analysisRef.current = next;
            setAnalysis(next);
          }
        },
        (failure: unknown) => {
          if (
            !controller.signal.aborted &&
            expressionRef.current === expression &&
            contextRef.current === context
          ) {
            analysisRef.current = null;
            setAnalysis(null);
            setGeometryError(message(failure));
          }
        }
      );
    }, 150);
    return () => {
      window.clearTimeout(timer);
      controller.abort();
    };
  }, [client, expression, ready, context]);

  /**
   * Applies a rewrite only if the analyzed expression remains current.
   * @param handles - Analysis the rewrite was based on.
   * @param operation - Service request producing a rewritten expression.
   * @returns A promise that resolves after the rewrite attempt.
   */
  async function rewrite(
    handles: GeometryHandleAnalysis,
    operation: (signal: AbortSignal) => Promise<string>
  ) {
    const current = analysisRef.current;
    const originalContext = contextRef.current;
    if (!current || current.handles !== handles || !originalContext) {
      setError("The expression changed before the geometry edit.");
      return;
    }
    const original = current.expression;
    const controller = new AbortController();
    setPending(true);
    setError("");
    try {
      const rewritten = await operation(controller.signal);
      if (
        expressionRef.current !== original ||
        analysisRef.current?.handles !== handles ||
        contextRef.current !== originalContext
      ) {
        throw new Error("The expression changed during the geometry edit.");
      }
      const refreshedHandles = await client.analyzeGeometryHandles(
        rewritten,
        controller.signal
      );
      if (
        expressionRef.current !== original ||
        analysisRef.current?.handles !== current.handles ||
        contextRef.current !== originalContext
      ) {
        throw new Error("The expression changed during the geometry edit.");
      }
      const next = { expression: rewritten, handles: refreshedHandles };
      // Publish geometry before the handle's commit promise clears its preview.
      flushSync(() => {
        expressionRef.current = rewritten;
        analysisRef.current = next;
        setExpression(rewritten);
        setValue(rewritten);
        setAnalysis(next);
        setGeometryError("");
      });
    } catch (failure) {
      if (contextRef.current === originalContext) setError(message(failure));
    } finally {
      setPending(false);
    }
  }

  /**
   * Rewrites the expression with component edits from a completed drag.
   * @param handles - Analysis captured at drag start.
   * @param edits - Component edits to apply.
   * @returns A promise that resolves after the rewrite attempt.
   */
  const commit: GeometryHandlesProps["onCommit"] = (handles, edits) =>
    rewrite(handles, (signal) =>
      client.editGeometryHandle(handles.handleId, edits, signal)
    );
  /**
   * Inserts a vertex on an analyzed polygon edge.
   * @param handles - Current polygon analysis.
   * @param edgeIndex - Zero-based edge index.
   * @returns A promise that resolves after the rewrite attempt.
   */
  const insertVertex: NonNullable<GeometryHandlesProps["onInsertVertex"]> = (
    handles,
    edgeIndex
  ) =>
    rewrite(handles, (signal) =>
      client.insertPolygonVertex(handles.handleId, edgeIndex, signal)
    );
  /**
   * Removes a vertex from an analyzed polygon.
   * @param handles - Current polygon analysis.
   * @param vertexIndex - Zero-based vertex index.
   * @returns A promise that resolves after the rewrite attempt.
   */
  const removeVertex: NonNullable<GeometryHandlesProps["onRemoveVertex"]> = (
    handles,
    vertexIndex
  ) =>
    rewrite(handles, (signal) =>
      client.removePolygonVertex(handles.handleId, vertexIndex, signal)
    );

  return (
    <main>
      <h1>Expression and geometry editor demo</h1>
      <p>
        Edit the expression or drag yellow geometry handles to change literals
        and variable offsets. Gray handles are read-only. Press Ctrl+Space for
        completion, Tab to navigate snippet arguments, Enter to save, or Escape
        to discard changes. Plus and minus handles edit polygon vertices.
      </p>
      <form
        onSubmit={(event) => {
          event.preventDefault();
          setUrl(urlInput);
          setConnection((current) => current + 1);
        }}
      >
        <label>
          Expression service WebSocket
          <input
            value={urlInput}
            onChange={(event) => setUrlInput(event.target.value)}
          />
        </label>
        <button type="submit">Connect</button>
        <span role="status">{editable ? "Connected" : "Disconnected"}</span>
      </form>
      <section className="editor-demo-field" aria-label="Variable document">
        <h2>Variables</h2>
        <p>
          Changes are published live. Apply retries the current draft; Download
          saves it even when it has diagnostics.
        </p>
        <label>
          Open variables file
          <input
            type="file"
            accept=".txt,text/plain"
            onChange={(event) => {
              const file = event.currentTarget.files?.[0];
              event.currentTarget.value = "";
              if (file) void openVariables(file);
            }}
          />
        </label>
        <button type="button" onClick={downloadVariables}>
          Download variables
        </button>
        {fileError && <p role="alert">{fileError}</p>}
        <VariablesDocumentEditor
          ariaLabel="Variables"
          value={variables.source}
          onDraftChange={changeVariables}
          onApply={(source) => changeVariables(source, true)}
          diagnostics={variables.diagnostics}
          completionProvider={variableCompletion}
          typeHintsEnabled={variables.published}
        />
        <div
          role="status"
          aria-label="Variable document status"
          aria-busy={variables.updating}
        >
          {variables.updating
            ? "Updating variables..."
            : variables.error
              ? "Variables update failed."
              : !variables.published
                ? variables.hasPublished
                  ? "Invalid document; using last valid variables."
                  : "Invalid document; no valid variables available."
                : "Variables updated."}
        </div>
        {variables.error && <p role="alert">{variables.error}</p>}
      </section>
      <label>
        Shape
        <select
          value={shape}
          onChange={(event) => {
            const nextShape = Object.keys(examples).find(
              (key): key is keyof typeof examples => key === event.target.value
            );
            if (!nextShape) throw new Error("Unknown expression demo shape");
            const [name, , source] = examples[nextShape][0];
            setShape(nextShape);
            setVariant(name);
            changeExpression(source);
          }}
        >
          {Object.keys(examples).map((name) => (
            <option key={name}>{name}</option>
          ))}
        </select>
      </label>
      <label>
        Representation
        <select
          value={variant}
          onChange={(event) => {
            const next = examples[shape].find(
              ([name]) => name === event.target.value
            );
            if (!next)
              throw new Error("Unknown expression demo representation");
            setVariant(next[0]);
            changeExpression(next[2]);
          }}
        >
          {examples[shape].map(([name, label]) => (
            <option key={name} value={name}>
              {label}
            </option>
          ))}
        </select>
      </label>
      <div className="editor-demo-field">
        <div>Expression</div>
        <ExpressionInput
          ariaLabel="Expression"
          value={value}
          enabled={editable}
          provider={provider}
          onDraftChange={changeDraft}
          onCommit={setValue}
        />
      </div>
      <p>
        Committed expression: <output>{value}</output>
      </p>
      {error && <p role="alert">{error}</p>}
      {geometryError && (
        <p role="status" aria-label="Geometry analysis">
          Geometry: {geometryError}
        </p>
      )}
      {/* {analysis && analysis.expression !== expression && (
        <p role="status">Updating geometry...</p>
      )} */}
      <svg
        viewBox="-1 -7 11 8"
        aria-label="Geometry editor"
        role="img"
        aria-busy={Boolean(analysis && analysisRef.current !== analysis)}
        data-analyzed-expression={
          analysis && analysisRef.current === analysis
            ? analysis.expression
            : undefined
        }
      >
        <g ref={frame} transform="scale(1 -1)">
          <rect x={-1} y={-1} width={11} height={8} fill="#222b38" />
          {Array.from({ length: 10 }, (_, index) => (
            <path
              key={`x${index}`}
              d={`M ${index} -1 V 7`}
              stroke="#3b4959"
              strokeWidth={0.015}
            />
          ))}
          {Array.from({ length: 7 }, (_, index) => (
            <path
              key={`y${index}`}
              d={`M -1 ${index} H 10`}
              stroke="#3b4959"
              strokeWidth={0.015}
            />
          ))}
          {analysis && (
            <GeometryHandles
              geometry={analysis.handles}
              frame={frame}
              editable={
                ready &&
                !pending &&
                analysis.expression === expression &&
                analysisRef.current === analysis
              }
              onCommit={commit}
              onInsertVertex={insertVertex}
              onRemoveVertex={removeVertex}
              onError={(failure) => setError(message(failure))}
            />
          )}
        </g>
      </svg>
      {analysis && (
        <details aria-busy={analysisRef.current !== analysis}>
          <summary>Component editability</summary>
          <ul>
            {analysis.handles.components.map((item) => (
              <li key={item.id}>
                {item.id}: {item.value}{" "}
                {item.editable ? "(editable)" : `(${item.reason})`}
              </li>
            ))}
          </ul>
        </details>
      )}
    </main>
  );
}

const root = document.getElementById("root");
if (!root) throw new Error("Expression demo root is missing");
createRoot(root).render(<Demo />);
