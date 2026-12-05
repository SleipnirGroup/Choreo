import { spawn } from "node:child_process";
import { existsSync, mkdtempSync, rmSync, statSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { createServer } from "vite";
import { startExpressionWebSocketServer } from "../expression-service-websocket/src/index.mjs";

const root = fileURLToPath(new URL("..", import.meta.url));

function findServer() {
  const args = process.argv.slice(2);
  if (args.length > 0 && (args.length !== 2 || args[0] !== "--server")) {
    throw new Error("Usage: pnpm demo:geometry [--server <executable>]");
  }
  const specified = args[1] ?? process.env.EXPRESSION_SERVICE_BIN;
  const name =
    process.platform === "win32"
      ? "wpilib_expression_server.exe"
      : "wpilib_expression_server";
  const candidates = specified
    ? [resolve(specified)]
    : [
        join(root, "wpilib-expression-service", "build", name),
        join(root, "wpilib-expression-service", "build", "Debug", name),
        join(root, "wpilib-expression-service", "build", "Release", name),
        join(
          root,
          "build",
          "desktop-native",
          "wpilib-expression-service",
          name
        ),
        join(
          root,
          "build",
          "desktop-native",
          "wpilib-expression-service",
          "Debug",
          name
        ),
        join(
          root,
          "build",
          "desktop-native",
          "wpilib-expression-service",
          "Release",
          name
        )
      ];
  const executable = candidates.find(
    (candidate) => existsSync(candidate) && statSync(candidate).isFile()
  );
  if (!executable) {
    throw new Error(
      specified
        ? `Expression server executable not found: ${candidates[0]}`
        : "Expression server executable not found. Build wpilib_expression_server, then pass --server <executable>."
    );
  }
  return executable;
}

function checkServer(executable) {
  return new Promise((resolveCheck, rejectCheck) => {
    const child = spawn(executable, [], {
      stdio: ["pipe", "pipe", "pipe"],
      windowsHide: true
    });
    let output = Buffer.alloc(0);
    let stderr = "";
    let finished = false;
    const timer = setTimeout(
      () =>
        finish(
          new Error("Expression server did not respond within 10 seconds")
        ),
      10000
    );
    function finish(error) {
      if (finished) {
        return;
      }
      finished = true;
      clearTimeout(timer);
      child.kill();
      if (error) {
        rejectCheck(error);
      } else {
        resolveCheck();
      }
    }
    child.on("error", finish);
    child.stdin.on("error", finish);
    child.stdout.on("error", finish);
    child.stderr.on("error", finish);
    child.stderr.on("data", (chunk) => {
      stderr = (stderr + chunk.toString()).slice(-8192);
    });
    child.on("exit", (code, signal) => {
      finish(
        new Error(`Expression server exited (${code ?? signal}): ${stderr}`)
      );
    });
    child.stdout.on("data", (chunk) => {
      output = Buffer.concat([output, chunk]);
      const end = output.indexOf("\r\n\r\n");
      if (end < 0) {
        if (output.length > 8192) {
          finish(new Error("Expression server sent an oversized header"));
        }
        return;
      }
      const match = /^Content-Length: (\d+)$/i.exec(
        output.subarray(0, end).toString()
      );
      const length = match ? Number(match[1]) : NaN;
      if (!Number.isSafeInteger(length) || length > 1024 * 1024) {
        finish(new Error("Expression server sent an invalid response"));
        return;
      }
      if (output.length < end + 4 + length) {
        return;
      }
      try {
        const response = JSON.parse(
          output.subarray(end + 4, end + 4 + length).toString()
        );
        if (response.id !== 1 || !response.result) {
          throw new Error("Expression server rejected initialization");
        }
        finish();
      } catch (error) {
        finish(error);
      }
    });
    const request = JSON.stringify({
      jsonrpc: "2.0",
      id: 1,
      method: "initialize",
      params: { capabilities: {} }
    });
    child.stdin.write(
      `Content-Length: ${Buffer.byteLength(request)}\r\n\r\n${request}`
    );
  });
}

async function main() {
  const executable = findServer();
  await checkServer(executable);
  const temporary = mkdtempSync(join(tmpdir(), "geometry-demo-"));
  let vite;
  let service;
  try {
    vite = await createServer({
      configFile: false,
      root: join(root, "expression-ui", "demo"),
      cacheDir: join(temporary, "vite"),
      esbuild: { jsx: "automatic" },
      server: { host: "127.0.0.1", port: 4179, strictPort: false }
    });
    await vite.listen();
    const address = vite.httpServer?.address();
    if (!address || typeof address === "string") {
      throw new Error("Demo server did not provide a TCP address");
    }
    const origin = `http://127.0.0.1:${address.port}`;
    service = await startExpressionWebSocketServer({
      executable,
      allowedOrigins: [origin]
    });
    console.log(
      `Geometry demo: ${origin}/?service=${encodeURIComponent(service.url)}`
    );
    console.log("Press Ctrl+C to stop the demo.");
    await new Promise((done) => {
      process.once("SIGINT", done);
      process.once("SIGTERM", done);
    });
  } finally {
    if (service) {
      await service.close();
    }
    if (vite) {
      await vite.close();
    }
    rmSync(temporary, { recursive: true, force: true });
  }
}

main().catch((error) => {
  console.error(error instanceof Error ? error.message : String(error));
  process.exitCode = 1;
});
