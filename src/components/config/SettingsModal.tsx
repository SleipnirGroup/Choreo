import { Close } from "@mui/icons-material";
import { Fade, IconButton, Modal, Tab, Tabs } from "@mui/material";
import { observer } from "mobx-react";
import { Component } from "react";
import { uiState } from "../../document/DocumentManager";
import { SETTINGS_TAB_NAMES } from "../../document/UIData";
import KeyboardShortcutsPanel from "./KeyboardShortcutsPanel";
import RobotConfigSummary, {
  useEvaluatedRobotConfig
} from "./robotconfig/RobotConfigSummary";
import CodeGenConfigPanel from "./CodeGenConfigPanel";

function RobotConfigSettings() {
  return <RobotConfigSummary state={useEvaluatedRobotConfig()} />;
}

const SETTINGS_TABS: Record<
  (typeof SETTINGS_TAB_NAMES)[number],
  () => React.JSX.Element
> = {
  "Robot Config": () => <RobotConfigSettings />,
  Controls: () => <KeyboardShortcutsPanel />,
  "Code Generation": () => <CodeGenConfigPanel />
};

type Props = object;

type State = object;

class SettingsModal extends Component<Props, State> {
  state = {};
  render() {
    return (
      <Modal
        open={uiState.robotConfigOpen}
        onClose={() => uiState.setRobotConfigOpen(false)}
        closeAfterTransition
      >
        <Fade in={uiState.robotConfigOpen}>
          <div
            style={{
              position: "absolute",
              top: "50%",
              left: "50%",
              transform: "translate(-50%, -50%)",
              background: "var(--background-light-gray)",
              color: "white",
              width: "min-content",
              // padding: "8px",

              borderRadius: "10px",
              maxHeight: "90vh",
              display: "flex",
              flexDirection: "column"
            }}
          >
            <div
              style={{
                width: "100%",
                display: "flex",
                flexDirection: "row",
                justifyContent: "space-between"
              }}
            >
              <Tabs
                value={uiState.settingsTab}
                onChange={(_e, newValue) => uiState.setSettingsTab(newValue)}
                centered
                textColor="inherit"
                sx={{
                  ".MuiTabs-indicator": {
                    "background-color": "var(--select-yellow)"
                  },
                  ".Mui-selected": {
                    color: "white"
                  },
                  justifySelf: "center",
                  marginTop: "8px",
                  marginRight: "8px",
                  marginLeft: "8px"
                }}
              >
                {SETTINGS_TAB_NAMES.map((name) => (
                  <Tab key={name} label={name} />
                ))}
              </Tabs>
              <IconButton onClick={() => uiState.setRobotConfigOpen(false)}>
                <Close></Close>
              </IconButton>
            </div>
            <div style={{ paddingTop: 8, flexGrow: 1, overflowY: "scroll" }}>
              {SETTINGS_TAB_NAMES.map((name, i) => (
                <>{uiState.settingsTab == i && SETTINGS_TABS[name]()}</>
              ))}
            </div>
          </div>
        </Fade>
      </Modal>
    );
  }
}
export default observer(SettingsModal);
