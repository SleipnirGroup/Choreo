# Expression LSP packages

`cpp` contains an installable transport-independent LSP adapter
(`find_package(expression-lsp CONFIG REQUIRED)`, target
`choreo::expression_lsp`). The host supplies a completion catalog and handles
transport and document-URI policy. It depends on the independent completion
package and WPILib's `wpiutil` JSON library, but not WPILib geometry or any
Choreo document model.

It implements the expression-editing subset of LSP: initialization, full
document synchronization, completion, signature help, and versioned
diagnostics. It is not a general-purpose LSP implementation. In addition to
standard LSP messages, per-document settings use the extension
`workspace/didChangeConfiguration` with `{ settings: { uri, expectedType?,
expectedDimension?, automaticCompletion? } }`. Completion uses UTF-16 offsets
and optionally a single `$0` cursor snippet. Standard completion trigger kinds
override `automaticCompletion` when supplied; the setting is the fallback for
requests without trigger context. Completion items include `sortText` to
preserve the native ranking in LSP clients.

`ts` exports `ExpressionLanguageClient`, a browser WebSocket client for this
protocol. Supply a URL factory and optionally a language ID; the client sends
one JSON-RPC message per WebSocket text frame. It can also call the WPILib
service's `expression/analyze`, `expression/setVariables`, and
`expression/setDeclarations` extensions. It is tailored to this adapter's
completion and snippet format, not arbitrary LSP servers. Successful variable
and declaration configurations are replayed on reconnect, before new requests.

`expression-types` contains transport-neutral TypeScript completion types,
while `expression-ui-lsp` connects the client to the reusable React editor.
For Choreo, project validation, snapshots, transport URL, and evaluation-context
construction remain in the application adapter.
