import { useEffect, useRef } from "react";
import { ask } from "@tauri-apps/plugin-dialog";
import { toast } from "react-toastify";
import {
  doc,
  enqueueProjectOperation,
  projectSession,
  uiState
} from "./DocumentManager";
import { useExpressions } from "./ExpressionContext";
import { Commands } from "./tauriCommands";

export function NativeDevelopmentReload() {
  const expressions = useExpressions();
  const current = useRef(expressions);
  current.current = expressions;
  useEffect(() => {
    const hot = import.meta.hot;
    if (!hot) return;
    let active = true;
    let prompting = false;
    let latest: string | undefined;
    const prompt = async () => {
      if (prompting || !latest) return;
      prompting = true;
      try {
        const message = projectSession.isDirty
          ? "Native services were rebuilt. You have unsaved changes. Restart the services now? Running generation will be cancelled."
          : "Native services were rebuilt. Restart them now? Running generation will be cancelled.";
        if (!(await ask(message, { title: "Choreo", kind: "warning" }))) {
          latest = undefined;
          return;
        }
        if (!active || !latest) return;
        const version = latest;
        latest = undefined;
        await enqueueProjectOperation(async () => {
          if (!active || projectSession.isTransitioning) {
            throw new Error("Wait for the project transition to finish");
          }
          const context = current.current;
          context.beginNativeRestart();
          try {
            if (uiState.batchGenerating) await doc.cancelGenerationBatch();
            await context.generator?.cancelAll();
            await Commands.activateNativeBuild(version);
            context.reconnect();
          } catch (error) {
            context.cancelNativeRestart();
            throw error;
          }
        });
      } catch (error) {
        toast.error(`Could not restart native services: ${String(error)}`);
      } finally {
        prompting = false;
        if (active && latest) void prompt();
      }
    };
    const ready = ({ version }: { version: string }) => {
      latest = version;
      void prompt();
    };
    const failed = ({ message }: { message: string }) => {
      toast.error(message);
    };
    hot.on("choreo:native-ready", ready);
    hot.on("choreo:native-error", failed);
    return () => {
      active = false;
      hot.off("choreo:native-ready", ready);
      hot.off("choreo:native-error", failed);
    };
  }, []);
  return null;
}
