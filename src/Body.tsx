import { useEffect } from "react";
import AppMenu from "./AppMenu";
import Field from "./components/field/Field";
import PathAnimationPanel from "./components/field/PathAnimationPanel";
import Navbar from "./components/navbar/Navbar";
import Sidebar from "./components/sidebar/Sidebar";
import VariablesSidePanel from "./components/config/variables/VariablesSidePanel";
import { RobotConfigProvider } from "./components/config/robotconfig/RobotConfigSummary";
import { doc, setup } from "./document/DocumentManager";
import { ExpressionProvider } from "./document/ExpressionContext";
import { GenerationIntegration } from "./document/GenerationIntegration";
import { NativeDevelopmentReload } from "./document/NativeDevelopmentReload";

export default function Body() {
  useEffect(() => {
    void setup();
  }, []);
  return (
    <ExpressionProvider document={doc}>
      <RobotConfigProvider document={doc}>
        <GenerationIntegration />
        <NativeDevelopmentReload />
        <div className="App">
          <div className="Page">
            <AppMenu />
            <div style={{ display: "flex", flex: 1, minHeight: 0 }}>
              <div
                style={{
                  display: "flex",
                  flexDirection: "column",
                  flex: 1,
                  minWidth: 0
                }}
              >
                <div style={{ display: "flex", flex: 1, minHeight: 0 }}>
                  <Sidebar />
                  <div
                    style={{
                      display: "flex",
                      flexDirection: "column",
                      flex: 1,
                      minWidth: 0
                    }}
                  >
                    <Navbar />
                    <Field />
                  </div>
                </div>
                <PathAnimationPanel />
              </div>
              <VariablesSidePanel />
            </div>
          </div>
        </div>
      </RobotConfigProvider>
    </ExpressionProvider>
  );
}
