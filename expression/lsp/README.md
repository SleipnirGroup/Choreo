# Expression service client

`ts` exports `ExpressionLanguageClient`, a browser WebSocket client for the
native expression service. It initializes a connection, restores variables and
declarations after reconnecting, caches the catalog, and exposes evaluation and
geometry editing operations.

[`../ui-lsp`](../ui-lsp) adapts the client to the React editor. Completion,
signature help, syntax diagnostics, and parameter hints are computed locally
by [`../language`](../language); evaluation and geometry edits remain in the
native service. The service no longer implements LSP document or completion
methods.
