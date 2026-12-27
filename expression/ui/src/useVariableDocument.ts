import { useEffect, useMemo, useRef, useState } from "react";
import { parseDeclarationDocument } from "@choreo/expression-language";
import type { VariablesDocumentDiagnostic } from "./VariablesDocumentEditor";

/** Atomically publishes a valid document and returns UTF-16 diagnostic ranges. */
export interface VariableDocumentProvider {
  setVariableDocument(
    source: string,
    signal: AbortSignal
  ): Promise<readonly { message: string; start: number; end: number }[]>;
}

export interface UseVariableDocumentOptions {
  /** Initial source; subsequent changes use update. Defaults to empty. */
  initialSource?: string;
  /** Delay before publishing a revision, in milliseconds. Defaults to 150. */
  debounceMs?: number;
}

/** Source and monotonic revision owned by the host document. */
export interface VariableDocumentRevision {
  source: string;
  revision: number;
}

/**
 * Publishes a host-owned source without maintaining another editable document.
 * The provider serializes context-changing requests even after an abort.
 */
export function usePublishedVariableDocument(
  client: VariableDocumentProvider,
  document: VariableDocumentRevision,
  debounceMs = 150
) {
  const current = useRef(document);
  current.current = document;
  const currentClient = useRef(client);
  const clientGeneration = useRef(0);
  if (currentClient.current !== client) clientGeneration.current += 1;
  currentClient.current = client;
  const debounce = useRef(debounceMs);
  debounce.current = debounceMs;
  const request = useRef<AbortController | null>(null);
  const [attempt, setAttempt] = useState(0);
  const currentAttempt = useRef(attempt);
  const [result, setResult] = useState<{
    client: VariableDocumentProvider;
    clientGeneration: number;
    source: string;
    revision: number;
    attempt: number;
    hasPublished: boolean;
    diagnostics?: VariablesDocumentDiagnostic[];
    error?: string;
  } | null>(null);
  const parsed = useMemo(
    () => parseDeclarationDocument(document.source),
    [document.source]
  );
  const matching =
    result?.client === client &&
    result.clientGeneration === clientGeneration.current &&
    result.source === document.source &&
    result.revision === document.revision &&
    result.attempt === attempt
      ? result
      : null;
  const published =
    matching?.diagnostics !== undefined && matching.diagnostics.length === 0;
  const hasPublished =
    result?.client === client &&
    result.clientGeneration === clientGeneration.current &&
    result.hasPublished;
  const diagnostics = useMemo(() => {
    const items: VariablesDocumentDiagnostic[] = [...parsed.diagnostics];
    for (const diagnostic of matching?.diagnostics ?? []) {
      if (
        !items.some(
          (item) =>
            item.from === diagnostic.from &&
            item.to === diagnostic.to &&
            item.message === diagnostic.message
        )
      ) {
        items.push(diagnostic);
      }
    }
    return { source: document.source, items };
  }, [document.source, matching, parsed]);

  useEffect(() => {
    const controller = new AbortController();
    const generation = clientGeneration.current;
    request.current = controller;
    const { source, revision } = document;
    const isCurrent = () =>
      !controller.signal.aborted &&
      currentClient.current === client &&
      clientGeneration.current === generation &&
      current.current.source === source &&
      current.current.revision === revision &&
      currentAttempt.current === attempt;
    const timer = window.setTimeout(() => {
      void Promise.resolve()
        .then(() => {
          controller.signal.throwIfAborted();
          return client.setVariableDocument(source, controller.signal);
        })
        .then(
          (items) => {
            if (isCurrent()) {
              setResult((previous) => ({
                client,
                clientGeneration: generation,
                source,
                revision,
                attempt,
                hasPublished:
                  items.length === 0 ||
                  (previous?.client === client &&
                    previous.clientGeneration === generation &&
                    previous.hasPublished),
                diagnostics: items.map(({ message, start, end }) => ({
                  message,
                  from: start,
                  to: end
                }))
              }));
            }
          },
          (error: unknown) => {
            if (isCurrent()) {
              setResult((previous) => ({
                client,
                clientGeneration: generation,
                source,
                revision,
                attempt,
                hasPublished:
                  previous?.client === client &&
                  previous.clientGeneration === generation &&
                  previous.hasPublished,
                error: error instanceof Error ? error.message : String(error)
              }));
            }
          }
        );
    }, debounce.current);
    return () => {
      window.clearTimeout(timer);
      controller.abort();
      if (request.current === controller) request.current = null;
    };
  }, [client, document.source, document.revision, attempt]);

  return {
    diagnostics,
    published,
    hasPublished,
    updating: matching === null,
    error: matching?.error,
    cancel: () => request.current?.abort(),
    retry: () => {
      request.current?.abort();
      currentAttempt.current += 1;
      setAttempt(currentAttempt.current);
    }
  };
}

/**
 * Parses and publishes document revisions, ignoring aborted or stale results.
 * The provider must serialize context-changing requests even after an abort.
 */
export function useVariableDocument(
  client: VariableDocumentProvider,
  { initialSource = "", debounceMs = 150 }: UseVariableDocumentOptions = {}
) {
  const [document, setDocument] = useState({
    source: initialSource,
    revision: 0
  });
  const current = useRef(document);
  const publication = usePublishedVariableDocument(
    client,
    document,
    debounceMs
  );

  function update(source: string, force = false) {
    if (!force && source === current.current.source) return;
    publication.cancel();
    const next = { source, revision: current.current.revision + 1 };
    current.current = next;
    setDocument(next);
  }

  return {
    source: document.source,
    diagnostics: publication.diagnostics,
    published: publication.published,
    hasPublished: publication.hasPublished,
    updating: publication.updating,
    error: publication.error,
    revision: document.revision,
    update,
    apply: (source: string) => update(source, true)
  };
}
