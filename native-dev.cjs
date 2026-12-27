const path = require("node:path");
const { spawn, spawnSync } = require("node:child_process");

const root = __dirname;
const build = spawnSync(process.execPath, ["build-native.cjs", "--dev"], {
  cwd: root,
  stdio: "inherit"
});
if (build.error) throw build.error;
if (build.status !== 0) process.exit(build.status ?? 1);

const vite = path.join(
  path.dirname(require.resolve("vite/package.json")),
  "bin",
  "vite.js"
);
const server = spawn(process.execPath, [vite], {
  cwd: root,
  stdio: "inherit",
  env: { ...process.env, CHOREO_NATIVE_WATCH: "1" }
});
server.on("error", (error) => {
  console.error(error);
  process.exitCode = 1;
});
server.on("exit", (code) => {
  process.exitCode = code ?? 1;
});
for (const signal of ["SIGINT", "SIGTERM"]) {
  process.on(signal, () => server.kill(signal));
}
