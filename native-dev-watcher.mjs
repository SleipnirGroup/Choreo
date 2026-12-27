import { randomUUID } from "node:crypto";
import { spawn } from "node:child_process";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.dirname(fileURLToPath(import.meta.url));
const watched = [
  "cmake",
  "document",
  "expression",
  "generator",
  "trajoptlib"
].map((directory) => path.join(root, ...directory.split("\\")));

export function nativeDevWatcher() {
  return {
    name: "choreo-native-dev-watcher",
    configureServer(server) {
      if (process.env.CHOREO_NATIVE_WATCH !== "1") return;
      let pending = false;
      let running = false;
      let timer;
      let closed = false;
      const rebuild = () => {
        if (closed || running || !pending) return;
        pending = false;
        running = true;
        const version = randomUUID();
        const child = spawn(
          process.execPath,
          [path.join(root, "build-native.cjs"), "--version", version],
          { cwd: root, stdio: "inherit" }
        );
        let spawnError;
        child.on("error", (error) => {
          spawnError = error;
        });
        child.on("close", (code) => {
          running = false;
          if (closed) return;
          if (code !== 0) {
            const message = spawnError
              ? `Native rebuild failed: ${spawnError.message}`
              : `Native rebuild failed (exit code ${code})`;
            server.config.logger.error(message);
            server.ws.send("choreo:native-error", { message });
          } else if (!pending) {
            server.ws.send("choreo:native-ready", { version });
          }
          if (pending) rebuild();
        });
      };
      const onChange = (_event, file) => {
        const absolute = path.resolve(file);
        if (
          !watched.some((directory) => {
            const relative = path.relative(directory, absolute);
            return (
              relative !== "" &&
              !relative.startsWith("..") &&
              !path.isAbsolute(relative)
            );
          }) ||
          !(
            /(?:^|[\\/])CMakeLists\.txt$/i.test(absolute) ||
            /\.(?:c|cc|cpp|cxx|h|hpp|hxx|inl|ipp|inc|cmake|json|cmake\.in)$/i.test(
              absolute
            )
          )
        ) {
          return;
        }
        pending = true;
        clearTimeout(timer);
        timer = setTimeout(rebuild, 300);
      };
      server.watcher.add(watched);
      server.watcher.on("all", onChange);
      server.httpServer?.once("close", () => {
        closed = true;
        clearTimeout(timer);
        server.watcher.off("all", onChange);
        // Let an active build finish so its CMake child is not orphaned.
      });
    }
  };
}
