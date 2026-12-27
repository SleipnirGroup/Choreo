const assert = require("node:assert/strict");
const { spawnSync } = require("node:child_process");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const test = require("node:test");

const script = path.resolve(__dirname, "..", "copy-sidecar.cjs");
const rustc = spawnSync("rustc", ["-vV"], { encoding: "utf8" });
assert.equal(rustc.status, 0, rustc.stderr);
const host = rustc.stdout.match(/^host: (.+)$/m)?.[1].trim();
assert.ok(host);
const extension = process.platform === "win32" ? ".exe" : "";

function fixture(t) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "choreo-sidecar-test-"));
  t.after(() => fs.rmSync(root, { recursive: true }));
  fs.mkdirSync(path.join(root, "target", "release"), { recursive: true });
  return root;
}

function copy(root, triple) {
  return spawnSync(process.execPath, [script, "worker", "./target"], {
    cwd: root,
    encoding: "utf8",
    env: {
      ...process.env,
      TAURI_ENV_TARGET_TRIPLE: triple,
      TAURI_ENV_FAMILY: process.platform === "win32" ? "windows" : "unix"
    }
  });
}

test("prefers the requested target over a stale host binary", (t) => {
  const root = fixture(t);
  fs.writeFileSync(
    path.join(root, "target", "release", `worker${extension}`),
    "host"
  );
  fs.mkdirSync(path.join(root, "target", host, "release"), { recursive: true });
  fs.writeFileSync(
    path.join(root, "target", host, "release", `worker${extension}`),
    "target"
  );
  const result = copy(root, host);
  assert.equal(result.status, 0, result.stderr);
  assert.equal(
    fs.readFileSync(
      path.join(root, "target", `worker-${host}${extension}`),
      "utf8"
    ),
    "target"
  );
});

test("allows a native build without a target-specific directory", (t) => {
  const root = fixture(t);
  fs.writeFileSync(
    path.join(root, "target", "release", `worker${extension}`),
    "host"
  );
  const result = copy(root, host);
  assert.equal(result.status, 0, result.stderr);
  assert.equal(
    fs.readFileSync(
      path.join(root, "target", `worker-${host}${extension}`),
      "utf8"
    ),
    "host"
  );
});

test("rejects a host binary when cross-compiling", (t) => {
  const root = fixture(t);
  fs.writeFileSync(
    path.join(root, "target", "release", `worker${extension}`),
    "host"
  );
  const result = copy(root, "different-target");
  assert.notEqual(result.status, 0);
  assert.match(result.stderr, /Cannot use host sidecar/);
});

test("publishes the selected architecture over newer staged files", (t) => {
  const arch = { x64: "x86_64", arm64: "aarch64" }[process.arch];
  const suffix = {
    win32: "pc-windows-msvc",
    darwin: "apple-darwin",
    linux: "unknown-linux-gnu"
  }[process.platform];
  if (!arch || !suffix) return t.skip("Unsupported native host");
  const root = fixture(t);
  const scriptCopy = path.join(root, "build-native.cjs");
  fs.copyFileSync(
    path.resolve(__dirname, "..", "build-native.cjs"),
    scriptCopy
  );
  const stub = path.join(root, "cmake-stub.cjs");
  fs.writeFileSync(
    stub,
    `require("node:child_process").spawnSync = (command, args) => {
      if (process.env.CHOREO_CMAKE_LOG)
        require("node:fs").appendFileSync(process.env.CHOREO_CMAKE_LOG, JSON.stringify(args) + "\\n");
      return { status: 0 };
    };`
  );
  const libraries =
    process.platform === "win32"
      ? [
          "wpiutil.dll",
          "telemetry.dll",
          "tunables.dll",
          "wpimath.dll",
          "wpinet.dll"
        ]
      : ["wpiutil", "telemetry", "tunables", "wpimath", "wpinet"].map(
          (name) =>
            `lib${name}.${process.platform === "darwin" ? "dylib" : "so"}`
        );
  const files = [
    `choreo_generator${extension}`,
    `choreo_document_server${extension}`,
    ...libraries
  ];
  const stage = path.join(root, "target", "choreo-native");
  const install = path.join(
    root,
    "target",
    "n",
    `${process.platform}-${arch}`,
    "s"
  );
  fs.mkdirSync(stage, { recursive: true });
  fs.mkdirSync(install, { recursive: true });
  for (const file of files) {
    fs.writeFileSync(path.join(stage, file), "old architecture");
    fs.writeFileSync(path.join(install, file), "selected architecture");
    fs.utimesSync(path.join(stage, file), new Date(2100, 0), new Date(2100, 0));
  }
  const result = spawnSync(process.execPath, ["--require", stub, scriptCopy], {
    encoding: "utf8",
    env: { ...process.env, TAURI_ENV_TARGET_TRIPLE: `${arch}-${suffix}` }
  });
  assert.equal(result.status, 0, result.stderr);
  for (const file of files) {
    assert.equal(
      fs.readFileSync(path.join(stage, file), "utf8"),
      "selected architecture"
    );
  }
  fs.writeFileSync(path.join(stage, files[0]), "running version");
  const dev = spawnSync(
    process.execPath,
    ["--require", stub, scriptCopy, "--dev"],
    {
      encoding: "utf8",
      env: { ...process.env, TAURI_ENV_TARGET_TRIPLE: `${arch}-${suffix}` }
    }
  );
  assert.equal(dev.status, 0, dev.stderr);
  const versions = path.join(root, "target", "choreo-native-versions");
  const active = fs.readFileSync(path.join(versions, "active"), "utf8");
  assert.match(active, /^[a-f0-9-]{36}$/);
  assert.equal(
    fs.readFileSync(path.join(stage, files[0]), "utf8"),
    "running version"
  );
  assert.equal(
    fs.readFileSync(path.join(versions, active, files[0]), "utf8"),
    "selected architecture"
  );
  const next = "12345678-1234-1234-1234-123456789abc";
  const rebuild = spawnSync(
    process.execPath,
    ["--require", stub, scriptCopy, "--version", next],
    {
      encoding: "utf8",
      env: { ...process.env, TAURI_ENV_TARGET_TRIPLE: `${arch}-${suffix}` }
    }
  );
  assert.equal(rebuild.status, 0, rebuild.stderr);
  assert.equal(fs.readFileSync(path.join(versions, "active"), "utf8"), active);
  assert.equal(
    fs.readFileSync(path.join(versions, next, files[0]), "utf8"),
    "selected architecture"
  );
  if (process.platform === "win32") {
    const log = path.join(root, "cmake-args.log");
    const ninja = spawnSync(process.execPath, ["--require", stub, scriptCopy], {
      encoding: "utf8",
      env: {
        ...process.env,
        CMAKE_GENERATOR: "Ninja",
        CHOREO_CMAKE_LOG: log,
        TAURI_ENV_TARGET_TRIPLE: `${arch}-${suffix}`
      }
    });
    assert.equal(ninja.status, 0, ninja.stderr);
    const configure = JSON.parse(fs.readFileSync(log, "utf8").split("\n")[0]);
    assert.equal(configure[configure.indexOf("-G") + 1], "Ninja");
    assert.equal(configure.includes("-A"), false);
  }
});
