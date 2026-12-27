import { observer } from "mobx-react";
import { doc, uiState } from "../../../document/DocumentManager";
import { useEvaluatedRobotConfig } from "../robotconfig/RobotConfigSummary";
import VariablesEditor from "./VariablesEditor";

export default observer(function VariablesSidePanel() {
  const { config, error } = useEvaluatedRobotConfig();
  if (!uiState.variablesPanelOpen) return null;
  return (
    <aside
      id="variables-panel"
      aria-label="Variables document"
      style={{
        width: "min(560px, 55vw)",
        minWidth: 0,
        overflow: "auto",
        borderLeft: "thin solid var(--divider-gray)",
        background: "var(--background-light-gray)"
      }}
    >
      <VariablesEditor
        document={doc}
        configError={error}
        hasPreviousConfig={config !== undefined}
      />
    </aside>
  );
});
