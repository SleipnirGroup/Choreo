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
  const currentClient = useRef(client);
  const clientGeneration = useRef(0);
  if (currentClient.current !== client) clientGeneration.current += 1;
  currentClient.current = client;
  const debounce = useRef(debounceMs);
  debounce.current = debounceMs;
  const request = useRef<AbortController | null>(null);
  const [result, setResult] = useState<{
    client: VariableDocumentProvider;
    clientGeneration: number;
    revision: number;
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
    result.revision === document.revision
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

  function update(source: string, force = false) {
    if (!force && source === current.current.source) return;
    request.current?.abort();
    const next = { source, revision: current.current.revision + 1 };
    current.current = next;
    setDocument(next);
  }

  useEffect(() => {
    const controller = new AbortController();
    const generation = clientGeneration.current;
    request.current = controller;
    const timer = window.setTimeout(() => {
      void Promise.resolve()
        .then(() => {
          controller.signal.throwIfAborted();
          return client.setVariableDocument(document.source, controller.signal);
        })
        .then(
          (items) => {
            if (
              !controller.signal.aborted &&
              currentClient.current === client &&
              clientGeneration.current === generation &&
              current.current.revision === document.revision
            ) {
              setResult((previous) => ({
                client,
                clientGeneration: generation,
                revision: document.revision,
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
            if (
              !controller.signal.aborted &&
              currentClient.current === client &&
              clientGeneration.current === generation &&
              current.current.revision === document.revision
            ) {
              setResult((previous) => ({
                client,
                clientGeneration: generation,
                revision: document.revision,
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
  }, [client, document]);

  return {
    source: document.source,
    diagnostics,
    published,
    hasPublished,
    updating: matching === null,
    error: matching?.error,
    revision: document.revision,
    update,
    apply: (source: string) => update(source, true)
  };
}
