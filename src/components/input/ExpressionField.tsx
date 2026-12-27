import { Tooltip } from "@mui/material";
import { ExpressionInput } from "@choreo/expression-ui";
import { createExpressionProvider } from "@choreo/expression-ui-lsp";
import { useMemo } from "react";
import { useExpressions } from "../../document/ExpressionContext";
import styles from "./InputList.module.css";

export default function ExpressionField({
  label,
  ariaLabel,
  description,
  source,
  expectedType,
  onDraftChange,
  onCommit
}: {
  label: string;
  ariaLabel?: string;
  description?: string;
  source: string;
  expectedType?: string;
  onDraftChange?: (source: string) => void;
  onCommit: (source: string) => void;
}) {
  const expression = useExpressions();
  const provider = useMemo(
    () =>
      expression.client
        ? createExpressionProvider({ client: expression.client, expectedType })
        : undefined,
    [expression.client, expression.published, expectedType]
  );
  return (
    <>
      <Tooltip title={description ?? ""}>
        <span className={styles.Title}>{label}</span>
      </Tooltip>
      <ExpressionInput
        ariaLabel={ariaLabel ?? label}
        showPreview={false}
        value={source}
        provider={provider}
        onDraftChange={onDraftChange}
        onCommit={onCommit}
      />
    </>
  );
}
