const fs = require("fs");
const { spawnSync } = require("child_process");
const { exit } = require("process");

const [name, newPathRoot] = process.argv.slice(2);

const extension = process.env.TAURI_ENV_FAMILY === "windows" ? ".exe" : "";
const targetTriple = process.env.TAURI_ENV_TARGET_TRIPLE;
if (!targetTriple) {
  throw new Error("TAURI_ENV_TARGET_TRIPLE is required");
}

const oldPathNative = `./target/release/${name}${extension}`;
const oldPath = `./target/${targetTriple}/release/${name}${extension}`;
const newPath = `${newPathRoot}/${name}-${targetTriple}${extension}`;

let path;
if (fs.existsSync(oldPath)) {
  path = oldPath;
} else if (fs.existsSync(oldPathNative)) {
  const result = spawnSync("rustc", ["-vV"], { encoding: "utf8" });
  if (result.error) throw result.error;
  if (result.status !== 0) throw new Error(`rustc failed: ${result.stderr}`);
  const host = result.stdout.match(/^host: (.+)$/m)?.[1].trim();
  if (!host) throw new Error("Cannot determine the Rust host target");
  if (targetTriple !== host) {
    throw new Error(
      `Cannot use host sidecar for cross-compiled target ${targetTriple}`
    );
  }
  path = oldPathNative;
} else {
  console.log(`No file found at ${oldPathNative} or ${oldPath}`);
  exit(1);
}

fs.copyFile(path, newPath, (err) => {
  if (err) {
    console.error(`Error copying ${path} to ${newPath}: ${err}`);
    exit(1);
  }
  console.log(`Copied ${path} to ${newPath}`);
});
