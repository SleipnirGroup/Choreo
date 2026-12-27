import { useMemo } from "react";
import { observer } from "mobx-react";
import { Button } from "@mui/material";
import { VariablesDocumentEditor } from "@choreo/expression-ui";
import { createVariableDocumentCompletionProvider } from "@choreo/expression-ui-lsp";
import { useExpressions } from "../../../document/ExpressionContext";

type VariablesDocument = {
  readonly variablesSource: string;
  readonly variablesRevision: number;
  setVariablesSource(source: string): void;
};

export default observer(function VariablesEditor({
  document,
  configError,
  hasPreviousConfig
}: {
  document: VariablesDocument;
  configError: string | null;
  hasPreviousConfig: boolean;
}) {
  const expression = useExpressions();
  const completionProvider = useMemo(
    () =>
      expression.client
        ? createVariableDocumentCompletionProvider(expression.client)
        : undefined,
    [expression.client, expression.published, document.variablesRevision]
  );
  return (
    <div style={{ margin: 8, maxWidth: 900 }}>
      {configError && (
        <div
          role="alert"
          style={{
            position: "sticky",
            top: 0,
            zIndex: 1,
            padding: 8,
            background: "var(--background-light-gray)",
            color: "var(--expression-diagnostic-color, #ff7777)"
          }}
        >
          Robot configuration: {configError}
          {hasPreviousConfig && (
            <div>
              Field previews use the previous valid robot configuration.
            </div>
          )}
        </div>
      )}
      <VariablesDocumentEditor
        ariaLabel="Variables and robot configuration"
        value={document.variablesSource}
        onDraftChange={(source) => document.setVariablesSource(source)}
        onApply={(source) => {
          document.setVariablesSource(source);
          expression.retry();
        }}
        diagnostics={expression.diagnostics}
        completionProvider={completionProvider}
        typeHintsEnabled={expression.published}
      />
      {expression.error && (
        <div role="alert">
          {expression.error} <Button onClick={expression.retry}>Retry</Button>
        </div>
      )}
      {!expression.published && expression.hasPublished && (
        <div role="status">Previews use the previous valid variables.</div>
      )}
      {!expression.published &&
        !expression.hasPublished &&
        !expression.error && (
          <div role="status">
            {expression.updating
              ? "Updating expressions..."
              : "Fix the variables document to enable expression evaluation."}
          </div>
        )}
    </div>
  );
});
