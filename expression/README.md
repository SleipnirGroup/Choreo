# Expression infrastructure

This directory contains the expression core, evaluation library, service,
TypeScript editing language, and `wpilib-extras`. To build and test them together:

```powershell
cmake -S .\expression -B .\expression\build
cmake --build .\expression\build --config RelWithDebInfo
ctest --test-dir .\expression\build -C RelWithDebInfo --output-on-failure
```

The unified build enables all tests by default when configured directly and
requires Python 3 for the service's stdio integration tests. The individual
packages can still be configured separately; see the [core](core/README.md),
[evaluation](evaluation/README.md), and [service](service/README.md) guides.

The [React UI package](ui/README.md) provides reusable expression inputs and
geometry handles. Its TypeScript client, shared types, LSP adapter, and
standalone WebSocket host live in `lsp/ts`, `types`, `ui-lsp`, and
`service/websocket`, respectively. Install the root pnpm workspace dependencies
to use these packages or run the standalone expression editor and geometry
demos.

`language` implements expression parsing, completion, signature help, and
parameter hints in TypeScript. Hosts supply a catalog of declarations, units,
and overloads; the React service adapter obtains and caches that catalog from
the native service. Editing assistance runs locally, while evaluation and
geometry editing remain in the native service.

The expression workflow also runs the TypeScript checks, WebSocket and demo
launcher tests, language tests, and Playwright browser tests against the native
service.
