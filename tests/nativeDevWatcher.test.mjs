import assert from "node:assert/strict";
import { EventEmitter } from "node:events";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { test } from "node:test";
import { fileURLToPath, pathToFileURL } from "node:url";
import { createServer } from "vite";

async function waitFor(condition) {
  const deadline = Date.now() + 10000;
  while (!condition()) {
    if (Date.now() > deadline) throw new Error("Timed out");
    await new Promise((resolve) => setTimeout(resolve, 20));
  }
}

function copyWatcher(root) {
  const modulePath = path.join(root, "native-dev-watcher.mjs");
  fs.copyFileSync(
    fileURLToPath(new URL("../native-dev-watcher.mjs", import.meta.url)),
    modulePath
  );
  return import(pathToFileURL(modulePath).href);
}

test("rebuilds native changes serially and reports only current builds", async (t) => {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "choreo-native-watch-"));
  const previous = process.env.CHOREO_NATIVE_WATCH;
  const httpServer = new EventEmitter();
  t.after(async () => {
    httpServer.emit("close");
    if (previous === undefined) delete process.env.CHOREO_NATIVE_WATCH;
    else process.env.CHOREO_NATIVE_WATCH = previous;
    await fs.promises.rm(root, {
      recursive: true,
      force: true,
      maxRetries: 30,
      retryDelay: 100
    });
  });
  fs.writeFileSync(
    path.join(root, "build-native.cjs"),
    `const fs = require("node:fs");
     fs.appendFileSync("calls", process.argv[3] + "\\n");
     fs.appendFileSync("pids", process.pid + "\\n");
     setTimeout(() => {
       fs.appendFileSync("finished", "done\\n");
       process.exit(fs.existsSync("fail") ? 1 : 0);
     }, 500);`
  );
  process.env.CHOREO_NATIVE_WATCH = "1";
  const { nativeDevWatcher } = await copyWatcher(root);
  const watcher = new EventEmitter();
  watcher.add = () => {};
  const events = [];
  nativeDevWatcher().configureServer({
    watcher,
    httpServer,
    config: { logger: { error: () => {} } },
    ws: { send: (name, data) => events.push({ name, data }) }
  });

  watcher.emit("all", "change", path.join(root, "expression", "ui", "file.ts"));
  watcher.emit("all", "change", path.join(root, "outside.cpp"));
  await new Promise((resolve) => setTimeout(resolve, 350));
  assert.equal(fs.existsSync(path.join(root, "calls")), false);

  const source = path.join(root, "generator", "src", "main.cpp");
  watcher.emit("all", "change", source);
  await waitFor(() => fs.existsSync(path.join(root, "calls")));
  watcher.emit("all", "change", source);
  await waitFor(() =>
    events.some((event) => event.name === "choreo:native-ready")
  );
  const calls = fs
    .readFileSync(path.join(root, "calls"), "utf8")
    .trim()
    .split("\n");
  assert.equal(calls.length, 2);
  assert.deepEqual(events, [
    { name: "choreo:native-ready", data: { version: calls[1] } }
  ]);

  fs.writeFileSync(path.join(root, "fail"), "");
  watcher.emit("all", "change", source);
  await waitFor(() =>
    events.some((event) => event.name === "choreo:native-error")
  );
  assert.match(events[1].data.message, /exit code 1/);

  fs.rmSync(path.join(root, "fail"));
  watcher.emit("all", "change", source);
  await waitFor(
    () =>
      fs.readFileSync(path.join(root, "pids"), "utf8").trim().split("\n")
        .length === 4
  );
  const pid = Number(
    fs.readFileSync(path.join(root, "pids"), "utf8").trim().split("\n").at(-1)
  );
  httpServer.emit("close");
  await waitFor(
    () =>
      fs.readFileSync(path.join(root, "finished"), "utf8").trim().split("\n")
        .length === 4
  );
  await waitFor(() => {
    try {
      process.kill(pid, 0);
      return false;
    } catch (error) {
      if (error.code === "ESRCH") return true;
      throw error;
    }
  });
  assert.equal(events.length, 2);
});

test("Vite detects native source changes and publishes a rebuild", async (t) => {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "choreo-native-vite-"));
  const previous = process.env.CHOREO_NATIVE_WATCH;
  let server;
  t.after(async () => {
    if (server) await server.close();
    if (previous === undefined) delete process.env.CHOREO_NATIVE_WATCH;
    else process.env.CHOREO_NATIVE_WATCH = previous;
    fs.rmSync(root, { recursive: true, force: true });
  });
  const source = path.join(root, "generator", "src", "main.cpp");
  fs.mkdirSync(path.dirname(source), { recursive: true });
  fs.writeFileSync(source, "original");
  fs.writeFileSync(
    path.join(root, "build-native.cjs"),
    `require("node:fs").writeFileSync("built", process.argv[3]);`
  );
  process.env.CHOREO_NATIVE_WATCH = "1";
  const { nativeDevWatcher } = await copyWatcher(root);
  server = await createServer({
    root,
    configFile: false,
    plugins: [nativeDevWatcher()],
    server: { host: "127.0.0.1", port: 0, ws: false },
    logLevel: "silent"
  });
  const events = [];
  server.ws.send = (name, data) => events.push({ name, data });
  await server.listen();
  await waitFor(() =>
    Object.hasOwn(server.watcher.getWatched(), path.dirname(source))
  );
  fs.writeFileSync(source, "changed");
  await waitFor(() =>
    events.some((event) => event.name === "choreo:native-ready")
  );
  assert.equal(
    fs.readFileSync(path.join(root, "built"), "utf8"),
    events[0].data.version
  );
});
