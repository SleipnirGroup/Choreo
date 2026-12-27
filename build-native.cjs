const fs = require("node:fs");
const path = require("node:path");
const { spawnSync } = require("node:child_process");
const { randomUUID } = require("node:crypto");

const root = __dirname;
const defaultStage = path.join(root, "target", "choreo-native");
fs.mkdirSync(defaultStage, { recursive: true });

if (process.argv.includes("--prepare")) {
  process.exit(0);
}

const dev = process.argv.includes("--dev");
const versionIndex = process.argv.indexOf("--version");
const version =
  versionIndex === -1
    ? dev
      ? randomUUID()
      : undefined
    : process.argv[versionIndex + 1];
if (
  (versionIndex !== -1 && !version) ||
  (version && !/^[a-f0-9-]{36}$/.test(version))
) {
  throw new Error("Invalid native build version");
}
const versions = path.join(root, "target", "choreo-native-versions");
const stage = version ? path.join(versions, version) : defaultStage;
if (version) fs.mkdirSync(stage, { recursive: true });

function run(command, args) {
  const result = spawnSync(command, args, { cwd: root, stdio: "inherit" });
  if (result.error) throw result.error;
  if (result.status !== 0) {
    throw new Error(`${command} failed with status ${result.status}`);
  }
}

function hostTriple() {
  const result = spawnSync("rustc", ["-vV"], { encoding: "utf8" });
  if (result.error) throw result.error;
  if (result.status !== 0) throw new Error(`rustc failed: ${result.stderr}`);
  const match = result.stdout.match(/^host: (.+)$/m);
  if (!match) throw new Error("Cannot determine the Rust host target");
  return match[1].trim();
}

const triple = process.env.TAURI_ENV_TARGET_TRIPLE || hostTriple();
const [architecture] = triple.split("-");
const nativeBuildRoot = path.join(
  root,
  "target",
  "n",
  `${process.platform}-${architecture}`
);
const install = path.join(nativeBuildRoot, "s");
let platformArgs = [];
let allowedFiles;
if (triple.endsWith("-pc-windows-msvc")) {
  if (process.platform !== "win32")
    throw new Error(`Cannot build ${triple} on ${process.platform}`);
  const platform = { x86_64: "x64", aarch64: "ARM64" }[architecture];
  if (!platform) throw new Error(`Unsupported native target: ${triple}`);
  platformArgs = process.env.CMAKE_GENERATOR?.startsWith("Ninja")
    ? ["-G", process.env.CMAKE_GENERATOR]
    : ["-G", "Visual Studio 17 2022", "-A", platform];
  allowedFiles = [
    "choreo_generator.exe",
    "choreo_document_server.exe",
    "wpiutil.dll",
    "telemetry.dll",
    "tunables.dll",
    "wpimath.dll",
    "wpinet.dll"
  ];
} else if (triple.endsWith("-apple-darwin")) {
  if (process.platform !== "darwin")
    throw new Error(`Cannot build ${triple} on ${process.platform}`);
  const platform = { x86_64: "x86_64", aarch64: "arm64" }[architecture];
  if (!platform) throw new Error(`Unsupported native target: ${triple}`);
  platformArgs = [`-DCMAKE_OSX_ARCHITECTURES=${platform}`];
  allowedFiles = [
    "choreo_generator",
    "choreo_document_server",
    "libwpiutil.dylib",
    "libtelemetry.dylib",
    "libtunables.dylib",
    "libwpimath.dylib",
    "libwpinet.dylib"
  ];
} else if (triple.endsWith("-unknown-linux-gnu")) {
  const hostArchitecture = { x64: "x86_64", arm64: "aarch64" }[process.arch];
  if (process.platform !== "linux" || architecture !== hostArchitecture) {
    throw new Error(
      `Native Linux builds require a matching host for ${triple}`
    );
  }
  allowedFiles = [
    "choreo_generator",
    "choreo_document_server",
    "libwpiutil.so",
    "libtelemetry.so",
    "libtunables.so",
    "libwpimath.so",
    "libwpinet.so"
  ];
} else {
  throw new Error(`Unsupported native target: ${triple}`);
}

const unexpected = fs
  .readdirSync(stage)
  .filter((file) => !allowedFiles.includes(file));
if (unexpected.length) {
  throw new Error(`Unexpected files in ${stage}: ${unexpected.join(", ")}`);
}

for (const [source, target, buildName] of [
  ["generator", "choreo_generator", "g"],
  [path.join("document", "service"), "choreo_document_server", "e"]
]) {
  const build = path.join(nativeBuildRoot, buildName);
  if (!fs.existsSync(path.join(build, "cmake_install.cmake"))) {
    run("cmake", [
      "-S",
      path.join(root, source),
      "-B",
      build,
      "-DBUILD_TESTING=OFF",
      "-DCMAKE_BUILD_TYPE=Release",
      ...platformArgs
    ]);
  }
  run("cmake", [
    "--build",
    build,
    "--config",
    "Release",
    "--target",
    target,
    "--parallel",
    "2"
  ]);
  run("cmake", [
    "--install",
    build,
    "--config",
    "Release",
    "--component",
    "ChoreoNativeRuntime",
    "--prefix",
    install
  ]);
}

for (const file of allowedFiles) {
  const source = path.join(install, file);
  if (!fs.statSync(source).isFile()) {
    throw new Error(`Missing native runtime file: ${file}`);
  }
  fs.copyFileSync(source, path.join(stage, file));
}

if (dev) {
  const manifest = path.join(versions, "active");
  const temporary = path.join(versions, `active-${version}`);
  fs.writeFileSync(temporary, version);
  fs.renameSync(temporary, manifest);
}

if (process.platform === "darwin" && !version) {
  for (const name of ["choreo_generator", "choreo_document_server"]) {
    fs.copyFileSync(
      path.join(stage, name),
      path.join(root, "target", `${name}-${triple}`)
    );
  }
}
