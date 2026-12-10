import { useMemo, useState } from "react";
import { createRoot } from "react-dom/client";
import VariablesDocumentEditor, {
  type VariablesDocumentDiagnostic,
  type VariableDocumentCompletionProvider
} from "../src/VariablesDocumentEditor";

const completionProvider: VariableDocumentCompletionProvider = {
  async complete({ source, cursor }) {
    if (source.includes("failure")) throw new Error("Completion unavailable");
    const text = source.slice(0, cursor);
    if (text.endsWith("slow")) {
      await new Promise((resolve) => setTimeout(resolve, 250));
      return {
        items: [
          {
            label: "slowResult",
            kind: "Variable",
            detail: "",
            signatures: [],
            edit: {
              start: cursor - 4,
              end: cursor,
              text: "slowResult",
              cursor: cursor + 6
            }
          }
        ],
        signatures: []
      };
    }
    if (text.endsWith("Len")) {
      return {
        items: [
          {
            label: "Length",
            kind: "Type",
            detail: "Declaration type",
            signatures: [],
            edit: {
              start: cursor - 3,
              end: cursor,
              text: "Length",
              cursor: cursor + 3
            }
          }
        ],
        signatures: []
      };
    }
    if (text.endsWith("Po")) {
      const start = cursor - 2;
      return {
        items: [
          {
            label: "Pose(x, y)",
            kind: "Constructor",
            detail: "Pose",
            signatures: [],
            edit: {
              start,
              end: cursor,
              text: "Pose(0 m, 0 m)",
              cursor: start + 14,
              tabstops: [
                { index: 1, start: 5, end: 8 },
                { index: 2, start: 10, end: 13 }
              ]
            }
          }
        ],
        signatures: []
      };
    }
    return { items: [], signatures: [] };
  }
};

function Fixture() {
  const [value, setValue] = useState("first = 1");
  const [diagnostics, setDiagnostics] = useState<{
    source: string;
    items: VariablesDocumentDiagnostic[];
  }>();
  const [applied, setApplied] = useState("");
  const [drafts, setDrafts] = useState(0);
  const [enabled, setEnabled] = useState(true);
  const [contextVersion, setContextVersion] = useState(0);
  const provider = useMemo(() => ({ ...completionProvider }), [contextVersion]);
  return (
    <>
      <VariablesDocumentEditor
        ariaLabel="Variables"
        value={value}
        onDraftChange={(draft) => {
          setValue(draft);
          setDrafts((count) => count + 1);
        }}
        onApply={setApplied}
        diagnostics={diagnostics}
        enabled={enabled}
        completionProvider={provider}
      />
      <output data-testid="source">{value}</output>
      <output data-testid="applied">{applied}</output>
      <output data-testid="drafts">{drafts}</output>
      <button onClick={() => setValue("😀 bad\nnext")}>External</button>
      <button
        onClick={() =>
          setDiagnostics({
            source: "😀 bad\nnext",
            items: [
              { message: "Bad name", from: 3, to: 6 },
              { message: "At end", from: 11, to: 11 }
            ]
          })
        }
      >
        Diagnose
      </button>
      <button onClick={() => setEnabled(false)}>Disable</button>
      <button
        onClick={() => {
          setEnabled(true);
          setValue("");
        }}
      >
        Reset
      </button>
      <button
        onMouseDown={(event) => event.preventDefault()}
        onClick={() => setContextVersion((version) => version + 1)}
      >
        Refresh completion
      </button>
    </>
  );
}

createRoot(document.getElementById("root")!).render(<Fixture />);
