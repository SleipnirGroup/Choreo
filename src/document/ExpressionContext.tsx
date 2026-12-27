import {
  createContext,
  useContext,
  useEffect,
  useMemo,
  useRef,
  useState,
  type ReactNode
} from "react";
import { observer } from "mobx-react";
import { ExpressionLanguageClient } from "@choreo/expression-lsp";
import { DocumentExpressionClient } from "@choreo/document-service";
import { toast } from "react-toastify";
import {
  usePublishedVariableDocument,
  type VariablesDocumentDiagnostic
} from "@choreo/expression-ui";
import { Commands, nativeGenerator } from "./tauriCommands";
import { GenerationController } from "./GenerationController";
import type { IProjectDocumentStore } from "./ProjectDocumentStore";

type ExpressionState = {
  client: ExpressionLanguageClient | null;
  documentClient: DocumentExpressionClient | null;
  generator: GenerationController | null;
  published: boolean;
  hasPublished: boolean;
  updating: boolean;
  diagnostics: {
    source: string;
    items: readonly VariablesDocumentDiagnostic[];
  };
  error?: string;
  retry: () => void;
};

const ExpressionContext = createContext<ExpressionState | null>(null);

const Published = observer(function Published({
  document,
  client,
  children
}: {
  document: IProjectDocumentStore;
  client: ExpressionLanguageClient;
  children: ReactNode;
}) {
  const publication = usePublishedVariableDocument(client, {
    source: document.variablesSource,
    revision: document.variablesRevision
  });
  const documentClient = useMemo(
    () => new DocumentExpressionClient(client),
    [client]
  );
  const current = useRef({ published: false, active: true });
  current.current.published = publication.published;
  const generator = useMemo(
    () =>
      new GenerationController(
        document,
        documentClient,
        nativeGenerator,
        () => current.current.active && current.current.published
      ),
    [document, documentClient]
  );
  useEffect(() => {
    current.current.active = true;
    return () => {
      current.current.active = false;
      void generator.cancelAll().catch((error: unknown) => {
        toast.error(
          `Could not cancel generators: ${error instanceof Error ? error.message : String(error)}`
        );
      });
    };
  }, [generator]);
  return (
    <ExpressionContext.Provider
      value={{
        client,
        documentClient,
        generator,
        published: publication.published,
        hasPublished: publication.hasPublished,
        updating: publication.updating,
        diagnostics: publication.diagnostics,
        error: publication.error,
        retry: publication.retry
      }}
    >
      {children}
    </ExpressionContext.Provider>
  );
});

const Connection = observer(function Connection({
  document,
  children
}: {
  document: IProjectDocumentStore;
  children: ReactNode;
}) {
  const [connection, setConnection] = useState<{
    client?: ExpressionLanguageClient;
    error?: string;
  }>({});
  const [attempt, setAttempt] = useState(0);
  useEffect(() => {
    let active = true;
    let client: ExpressionLanguageClient | undefined;
    setConnection({});
    void Commands.expressionServiceUrl().then(
      (url) => {
        if (!active) return;
        client = new ExpressionLanguageClient(() => url);
        setConnection({ client });
      },
      (error: unknown) => {
        if (active) {
          setConnection({
            error: error instanceof Error ? error.message : String(error)
          });
        }
      }
    );
    return () => {
      active = false;
      client?.dispose();
    };
  }, [attempt]);
  if (!connection.client) {
    return (
      <ExpressionContext.Provider
        value={{
          client: null,
          documentClient: null,
          generator: null,
          published: false,
          hasPublished: false,
          updating: connection.error === undefined,
          diagnostics: { source: document.variablesSource, items: [] },
          error: connection.error,
          retry: () => setAttempt((value) => value + 1)
        }}
      >
        {children}
      </ExpressionContext.Provider>
    );
  }
  return (
    <Published document={document} client={connection.client}>
      {children}
    </Published>
  );
});

export const ExpressionProvider = observer(function ExpressionProvider({
  document,
  children
}: {
  document: IProjectDocumentStore;
  children: ReactNode;
}) {
  return (
    <Connection key={document.sessionRevision} document={document}>
      {children}
    </Connection>
  );
});

export function useExpressions(): ExpressionState {
  const context = useContext(ExpressionContext);
  if (context === null) throw new Error("Missing v4 expression provider");
  return context;
}
