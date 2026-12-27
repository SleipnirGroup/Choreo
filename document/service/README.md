# Choreo expression service wrapper

This package layers Choreo-specific operations on a generic expression-service
session. The generic service remains unchanged; the wrapper does not own the
editable document. `choreo/evaluateConfig` materializes the current published
variables context and rejects an invalid current draft or unsupported mecanum
configuration. `choreo/evaluateGeneration` additionally returns a trajectory
copy with active expressions re-evaluated in that same context. Disabled
constraint and marker drafts are preserved without blocking evaluation.
The TypeScript client also evaluates motion without marker drafts when
checking a completed solve for freshness. `mergeGeneratedOutput` preserves
current edits and recomputes marker anchor times; callers must check that the
document and expression context have not changed since that evaluation.

`choreo_document_server` serves the generic and Choreo-specific requests over
the same stdio session. Rust's expression bridge launches this executable; the
desktop uses it to evaluate expressions before generation.
