import { spawn } from "node:child_process";
import { existsSync, mkdtempSync, rmSync, statSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { createServer } from "vite";
import { startExpressionWebSocketServer } from "../expression/service/websocket/src/index.mjs";

const root = fileURLToPath(new URL("..", import.meta.url));

function findServer(args, demo) {
  const built = args[0] === "--built";
  if (
    (built && args.length !== 1) ||
    (!built && args.length > 0 && (args.length !== 2 || args[0] !== "--server"))
  ) {
    throw new Error(`Usage: pnpm demo:${demo} [--server <executable>]`);
  }
  const specified = built
    ? undefined
    : (args[1] ?? process.env.EXPRESSION_SERVICE_BIN);
  const name =
    process.platform === "win32"
      ? "choreo_expression_server.exe"
      : "choreo_expression_server";
  const demoBuildCandidates = [
    join(root, "build-expression-demo", "service", "Release", name),
    join(root, "build-expression-demo", "service", name)
  ];
  const candidates = built
    ? demoBuildCandidates
    : specified
      ? [resolve(specified)]
      : [
          join(root, "expression", "build", "service", name),
          join(root, "expression", "build", "service", "Debug", name),
          join(root, "expression", "build", "service", "Release", name),
          join(root, "expression", "build", "service", "RelWithDebInfo", name),
          join(root, "expression", "service", "build", name),
          join(root, "expression", "service", "build", "Debug", name),
          join(root, "expression", "service", "build", "Release", name),
          join(root, "expression", "service", "build", "RelWithDebInfo", name),
          ...demoBuildCandidates
        ];
  const executable = candidates.find(
    (candidate) => existsSync(candidate) && statSync(candidate).isFile()
  );
  if (!executable) {
    throw new Error(
      built
        ? "The demo build did not produce choreo_expression_server."
        : specified
          ? `Expression server executable not found: ${candidates[0]}`
          : "Expression server executable not found. Build choreo_expression_server, then pass --server <executable>."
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
  const editor = process.argv[2] === "--editor";
  const demo = editor ? "expression" : "geometry";
  const executable = findServer(process.argv.slice(editor ? 3 : 2), demo);
  await checkServer(executable);
  const temporary = mkdtempSync(join(tmpdir(), "geometry-demo-"));
  let vite;
  let service;
  try {
    vite = await createServer({
      configFile: false,
      root: join(root, "expression", "ui", "demo"),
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
    const page = editor ? "/editor.html" : "/";
    console.log(
      `${editor ? "Expression editor" : "Geometry"} demo: ${origin}${page}?service=${encodeURIComponent(service.url)}`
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
