import { useEffect, useMemo, useRef, useState } from "react";
import { createRoot } from "react-dom/client";
import { ExpressionLanguageClient } from "@choreo/expression-lsp";
import {
  GeometryHandles,
  type GeometryHandlesProps
} from "@choreo/expression-ui";
import type { GeometryHandles as GeometryHandleAnalysis } from "@choreo/expression-types";
import "./style.css";

const examples = {
  Rectangle: "Rectangle(Pose(3 m, width, 30 deg), 3 m, 2 m)",
  "Rectangle corners":
    "Rectangle(Translation(2 m, 1 m), Translation(6 m, 4 m))",
  Ellipse: "Ellipse(Pose(4 m, 3 m, 30 deg), 2 m, 1 m)",
  Circle: "Ellipse(Translation(4 m, 3 m), 1.5 m)",
  Polygon:
    "[Translation(1 m, 1 m), Translation(5 m, width), Translation(3 m, 5 m)]",
  Pose: "Pose(3 m, width, 45 deg)",
  Translation: "Translation(3 m, 2 m)",
  "Polar translation (locked)": "Translation(3 m, Rotation(45 deg))",
  Rotation: "Rotation(45 deg)",
  Transform: "Transform(3 m, 2 m, 45 deg)",
  Twist: "Twist(3 m, 2 m, 45 deg)"
};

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
  const [ready, setReady] = useState(false);
  const [pending, setPending] = useState(false);
  const [error, setError] = useState("");
  const [expression, setExpression] = useState(examples.Rectangle);
  const expressionRef = useRef(expression);
  const [analysis, setAnalysis] = useState<{
    expression: string;
    handles: GeometryHandleAnalysis;
  } | null>(null);
  const analysisRef = useRef(analysis);
  const frame = useRef<SVGGElement | null>(null);

  /**
   * Updates the expression and invalidates its previous handle analysis.
   * @param next - Replacement expression text.
   * @returns Nothing.
   */
  function changeExpression(next: string) {
    expressionRef.current = next;
    analysisRef.current = null;
    setAnalysis(null);
    setExpression(next);
  }

  useEffect(() => {
    const controller = new AbortController();
    setReady(false);
    analysisRef.current = null;
    setAnalysis(null);
    setError("");
    void client
      .setVariables(
        [{ id: "width", name: "width", expression: "2 m" }],
        controller.signal
      )
      .then(() => setReady(true))
      .catch((failure: unknown) => {
        if (!controller.signal.aborted) {
          setError(message(failure));
        }
      });
    return () => {
      controller.abort();
      client.dispose();
    };
  }, [client]);

  useEffect(() => {
    if (!ready) {
      return;
    }
    const controller = new AbortController();
    setError("");
    void client.analyzeGeometryHandles(expression, controller.signal).then(
      (handles) => {
        if (
          !controller.signal.aborted &&
          expressionRef.current === expression
        ) {
          const next = { expression, handles };
          analysisRef.current = next;
          setAnalysis(next);
        }
      },
      (failure: unknown) => {
        if (!controller.signal.aborted) {
          setError(message(failure));
        }
      }
    );
    return () => controller.abort();
  }, [client, expression, ready]);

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
    if (!current || current.handles !== handles) {
      setError("The expression changed before the geometry edit.");
      return;
    }
    const original = current.expression;
    const controller = new AbortController();
    setPending(true);
    try {
      const rewritten = await operation(controller.signal);
      if (
        expressionRef.current !== original ||
        analysisRef.current?.handles !== handles
      ) {
        throw new Error("The expression changed during the geometry edit.");
      }
      changeExpression(rewritten);
    } catch (failure) {
      setError(message(failure));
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
      <h1>Geometry expression editor</h1>
      <p>
        Drag yellow handles to edit literals or variable offsets. Gray handles
        have non-editable expressions and remain read-only. Arrows show the
        available movement directions; curved arrows indicate rotation. Click
        plus handles to add polygon vertices and minus handles to remove them.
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
        <span>{ready ? "Connected" : "Disconnected"}</span>
      </form>
      <label>
        Example
        <select
          defaultValue="Rectangle"
          onChange={(event) =>
            changeExpression(
              examples[event.target.value as keyof typeof examples]
            )
          }
        >
          {Object.keys(examples).map((name) => (
            <option key={name}>{name}</option>
          ))}
        </select>
      </label>
      <label>
        Geometry expression
        <textarea
          aria-label="Geometry expression"
          rows={3}
          value={expression}
          onChange={(event) => changeExpression(event.target.value)}
        />
      </label>
      <p>
        Example context: <code>width = 2 m</code>
      </p>
      {error && <p role="alert">{error}</p>}
      <svg viewBox="-1 -7 11 8" aria-label="Geometry editor" role="img">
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
              editable={ready && !pending}
              onCommit={commit}
              onInsertVertex={insertVertex}
              onRemoveVertex={removeVertex}
              onError={(failure) => setError(message(failure))}
            />
          )}
        </g>
      </svg>
      {analysis && (
        <details>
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

createRoot(document.getElementById("root")!).render(<Demo />);
