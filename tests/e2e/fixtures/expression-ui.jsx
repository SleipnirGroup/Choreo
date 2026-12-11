import { useMemo, useState } from "react";
import { createRoot } from "react-dom/client";
import { ExpressionInput } from "@choreo/expression-ui";

const requests = [];
const analyses = [];
const closed = [];
const drafts = [];
const commits = [];
const hintRequests = [];
window.fixture = {
  requests,
  analyses,
  closed,
  drafts,
  commits,
  hintRequests,
  resolveAnalysis(index, preview) {
    analyses[index].resolve({ status: "valid", preview });
  },
  resolveAnalysisResult(index, result) {
    analyses[index].resolve(result);
  },
  rejectAnalysis(index, message) {
    analyses[index].reject(new Error(message));
  },
  resolveCompletion(index, result) {
    requests[index].resolve(result);
  },
  rejectCompletion(index, message) {
    requests[index].reject(new Error(message));
  },
  resolveHints(index, hints) {
    hintRequests[index].resolve(hints);
  },
  resolve(index, label) {
    requests[index].resolve({
      items: [
        {
          label,
          kind: "Variable",
          detail: "",
          signatures: [],
          edit: { start: 0, end: 1, text: label, cursor: label.length }
        }
      ],
      signatures: []
    });
  }
};

function App() {
  const [context, setContext] = useState(0);
  const [mounted, setMounted] = useState(true);
  const [value, setValue] = useState(
    new URLSearchParams(window.location.search).get("value") ?? "initial"
  );
  const [enabled, setEnabled] = useState(true);
  const provider = useMemo(
    () => ({
      complete(request, signal) {
        return new Promise((resolve, reject) => {
          requests.push({ request, signal, resolve, reject, context });
        });
      },
      analyze(expression, signal) {
        if (
          expression === "initial" &&
          !new URLSearchParams(window.location.search).has("trackInitial")
        ) {
          return Promise.resolve({ status: "valid" });
        }
        return new Promise((resolve, reject) => {
          analyses.push({ expression, signal, resolve, reject, context });
        });
      },
      ...(new URLSearchParams(window.location.search).has("invalidHints")
        ? { inlayHints: async () => [{ position: -1, label: "x" }] }
        : new URLSearchParams(window.location.search).has("deferredHints")
          ? {
              inlayHints(expression, signal) {
                return new Promise((resolve, reject) => {
                  hintRequests.push({
                    expression,
                    signal,
                    context,
                    resolve,
                    reject
                  });
                });
              }
            }
          : {}),
      close() {
        closed.push(context);
      }
    }),
    [context]
  );
  return (
    <>
      {mounted && (
        <ExpressionInput
          ariaLabel="Test expression"
          value={value}
          enabled={enabled}
          provider={provider}
          onDraftChange={(draft) => drafts.push(draft)}
          onCommit={(draft) => {
            commits.push(draft);
            return false;
          }}
        />
      )}
      <button onClick={() => setContext((value) => value + 1)}>
        Change provider
      </button>
      <button onClick={() => setMounted(false)}>Unmount</button>
      <button onClick={() => setValue("updated")}>Change value</button>
      <button onClick={() => setEnabled((current) => !current)}>
        Toggle enabled
      </button>
    </>
  );
}

createRoot(document.getElementById("root")).render(<App />);
