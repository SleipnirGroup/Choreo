import { useMemo, useState } from "react";
import { createRoot } from "react-dom/client";
import { ExpressionInput } from "@choreo/expression-ui";

const requests = [];
const analyses = [];
const closed = [];
window.fixture = {
  requests,
  analyses,
  closed,
  resolveAnalysis(index, preview) {
    analyses[index].resolve({ status: "valid", preview });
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
  const provider = useMemo(
    () => ({
      complete(request, signal) {
        return new Promise((resolve) => {
          requests.push({ request, signal, resolve, context });
        });
      },
      analyze(expression, signal) {
        return new Promise((resolve) => {
          analyses.push({ expression, signal, resolve, context });
        });
      },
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
          value="initial"
          provider={provider}
          onCommit={() => false}
        />
      )}
      <button onClick={() => setContext((value) => value + 1)}>
        Change provider
      </button>
      <button onClick={() => setMounted(false)}>Unmount</button>
    </>
  );
}

createRoot(document.getElementById("root")).render(<App />);
