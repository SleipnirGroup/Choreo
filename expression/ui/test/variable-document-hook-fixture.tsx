import { useState } from "react";
import { createRoot } from "react-dom/client";
import {
  usePublishedVariableDocument,
  useVariableDocument,
  type VariableDocumentProvider
} from "../src/useVariableDocument";

type Pending = {
  source: string;
  signal: AbortSignal;
  resolve: (result: { message: string; start: number; end: number }[]) => void;
  reject: (error: Error) => void;
};
const calls: Pending[] = [];
const provider = (): VariableDocumentProvider => ({
  setVariableDocument(source, signal) {
    return new Promise((resolve, reject) =>
      calls.push({ source, signal, resolve, reject })
    );
  }
});
const first = provider();
const second = provider();
const failing: VariableDocumentProvider = {
  setVariableDocument() {
    throw new Error("Synchronous failure");
  }
};
Object.assign(window, { variableDocumentCalls: calls });

function Fixture({ onControlled }: { onControlled: () => void }) {
  const [selected, setSelected] = useState(first);
  const [debounceMs, setDebounceMs] = useState(0);
  const document = useVariableDocument(selected, {
    initialSource: "width: Length = 2 m;",
    debounceMs
  });
  return (
    <>
      <output data-testid="state">
        {JSON.stringify({
          source: document.source,
          revision: document.revision,
          published: document.published,
          hasPublished: document.hasPublished,
          updating: document.updating,
          error: document.error,
          diagnostics: document.diagnostics.items
        })}
      </output>
      <button onClick={() => setSelected(first)}>First provider</button>
      <button onClick={() => setSelected(second)}>Second provider</button>
      <button onClick={() => setSelected(failing)}>Failing provider</button>
      <button onClick={() => setDebounceMs(10)}>Change delay</button>
      <button onClick={() => document.update("width: Length = 3 m;")}>
        Update once
      </button>
      <button onClick={() => document.update("width: Length = 4 m;")}>
        Update again
      </button>
      <button onClick={() => document.apply(document.source)}>Retry</button>
      <button onClick={onControlled}>Controlled mode</button>
    </>
  );
}

function ControlledFixture() {
  const [document, setDocument] = useState({
    source: "width: Length = 2 m;",
    revision: 1
  });
  const publication = usePublishedVariableDocument(first, document, 0);
  return (
    <>
      <output data-testid="state">
        {JSON.stringify({ ...publication, ...document })}
      </output>
      <button
        onClick={() =>
          setDocument({ source: "width: Length = 3 m;", revision: 2 })
        }
      >
        Edit host source
      </button>
      <button
        onClick={() =>
          setDocument({ source: "width: Length = 2 m;", revision: 3 })
        }
      >
        Undo host source
      </button>
      <button onClick={publication.retry}>Retry publication</button>
    </>
  );
}

function App() {
  const [controlled, setControlled] = useState(false);
  return controlled ? (
    <ControlledFixture />
  ) : (
    <Fixture onControlled={() => setControlled(true)} />
  );
}

createRoot(document.getElementById("root")!).render(<App />);
