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
import {
  GenerationController,
  type GenerationDocument
} from "./GenerationController";

type ExpressionDocument = GenerationDocument & {
  readonly variablesSource: string;
};

type ExpressionState = {
  client: ExpressionLanguageClient | null;
  documentClient: DocumentExpressionClient | null;
  generator: GenerationController | null;
  published: boolean;
  hasPublished: boolean;
  updating: boolean;
  variablesRevision: number;
  isCurrent: (variablesRevision: number) => boolean;
  diagnostics: {
    source: string;
    items: readonly VariablesDocumentDiagnostic[];
  };
  error?: string;
  retry: () => void;
  beginNativeRestart: () => void;
  cancelNativeRestart: () => void;
  reconnect: () => void;
};

const ExpressionContext = createContext<ExpressionState | null>(null);

const Published = observer(function Published({
  document,
  client,
  blocked,
  blockedRef,
  connectionError,
  beginNativeRestart,
  cancelNativeRestart,
  reconnect,
  children
}: {
  document: ExpressionDocument;
  client: ExpressionLanguageClient;
  blocked: boolean;
  blockedRef: React.RefObject<boolean>;
  connectionError?: string;
  beginNativeRestart: () => void;
  cancelNativeRestart: () => void;
  reconnect: () => void;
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
  current.current.published = publication.published && !blocked;
  const sessionRevision = document.sessionRevision;
  const generator = useMemo(
    () =>
      new GenerationController(
        document,
        documentClient,
        nativeGenerator,
        () =>
          current.current.active &&
          current.current.published &&
          !blockedRef.current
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
        published: publication.published && !blocked,
        hasPublished: publication.hasPublished,
        updating: publication.updating || blocked,
        variablesRevision: document.variablesRevision,
        isCurrent: (revision) =>
          current.current.active &&
          current.current.published &&
          !blockedRef.current &&
          document.sessionRevision === sessionRevision &&
          document.variablesRevision === revision,
        diagnostics: publication.diagnostics,
        error: connectionError ?? publication.error,
        retry: connectionError ? reconnect : publication.retry,
        beginNativeRestart,
        cancelNativeRestart,
        reconnect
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
  document: ExpressionDocument;
  children: ReactNode;
}) {
  const [connection, setConnection] = useState<{
    client?: ExpressionLanguageClient;
    error?: string;
  }>({});
  const [attempt, setAttempt] = useState(0);
  const [blocked, setBlocked] = useState(false);
  const blockedRef = useRef(false);
  const beginNativeRestart = () => {
    blockedRef.current = true;
    setBlocked(true);
  };
  const cancelNativeRestart = () => {
    blockedRef.current = false;
    setBlocked(false);
  };
  const reconnect = () => setAttempt((value) => value + 1);
  useEffect(() => {
    let active = true;
    let client: ExpressionLanguageClient | undefined;
    void Commands.expressionServiceUrl().then(
      (url) => {
        if (!active) return;
        client = new ExpressionLanguageClient(() => url);
        setConnection({ client });
        cancelNativeRestart();
      },
      (error: unknown) => {
        if (active) {
          setConnection((previous) => ({
            ...previous,
            error: error instanceof Error ? error.message : String(error)
          }));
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
          variablesRevision: document.variablesRevision,
          isCurrent: () => false,
          diagnostics: { source: document.variablesSource, items: [] },
          error: connection.error,
          retry: reconnect,
          beginNativeRestart,
          cancelNativeRestart,
          reconnect
        }}
      >
        {children}
      </ExpressionContext.Provider>
    );
  }
  return (
    <Published
      document={document}
      client={connection.client}
      blocked={blocked}
      blockedRef={blockedRef}
      connectionError={connection.error}
      beginNativeRestart={beginNativeRestart}
      cancelNativeRestart={cancelNativeRestart}
      reconnect={reconnect}
    >
      {children}
    </Published>
  );
});

export const ExpressionProvider = observer(function ExpressionProvider({
  document,
  children
}: {
  document: ExpressionDocument;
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
  if (context === null) throw new Error("Missing expression provider");
  return context;
}
