import { spawn } from "node:child_process";
import { WebSocket, WebSocketServer } from "ws";

const MAX_MESSAGE_BYTES = 1024 * 1024;
const MAX_BUFFERED_BYTES = 4 * MAX_MESSAGE_BYTES;
const MAX_HEADER_BYTES = 8192;

export async function startExpressionWebSocketServer({
  executable,
  allowedOrigins,
  port = 0,
  onError = (error) => console.error(error)
}) {
  if (typeof executable !== "string" || !executable) {
    throw new Error("An expression service executable is required");
  }
  if (!Array.isArray(allowedOrigins) || allowedOrigins.length === 0) {
    throw new Error("At least one allowed browser origin is required");
  }
  for (const origin of allowedOrigins) {
    const parsed = new URL(origin);
    if (
      !["http:", "https:"].includes(parsed.protocol) ||
      parsed.origin !== origin
    ) {
      throw new Error(`Invalid browser origin: ${origin}`);
    }
  }
  const origins = new Set(allowedOrigins);
  if (!Number.isInteger(port) || port < 0 || port > 65535) {
    throw new Error("Invalid WebSocket port");
  }

  const server = new WebSocketServer({
    host: "127.0.0.1",
    port,
    maxPayload: MAX_MESSAGE_BYTES,
    perMessageDeflate: false,
    verifyClient: ({ origin }) => origins.has(origin)
  });
  const children = new Set();
  server.on("connection", (socket) => {
    const child = spawn(executable, [], {
      stdio: ["pipe", "pipe", "pipe"],
      windowsHide: true
    });
    const finished = new Promise((resolve) => {
      child.once("close", resolve);
    });
    children.add(finished);
    finished.then(() => children.delete(finished));
    let buffer = Buffer.alloc(0);
    let stderr = "";
    let closing = false;
    const fail = (error) => {
      if (!closing) {
        onError(error);
        closing = true;
        socket.close(1011, "Expression service failed");
        child.kill();
      }
    };
    child.on("error", fail);
    child.stdin.on("error", fail);
    child.stdout.on("error", fail);
    child.stderr.on("error", fail);
    child.stderr.on("data", (chunk) => {
      stderr = (stderr + chunk.toString()).slice(-MAX_HEADER_BYTES);
    });
    child.on("exit", (code, signal) => {
      if (!closing) {
        fail(
          new Error(`Expression service exited (${code ?? signal}): ${stderr}`)
        );
      }
    });
    socket.on("error", fail);
    socket.on("close", () => {
      closing = true;
      child.kill();
    });
    socket.on("message", (data, binary) => {
      if (binary) {
        socket.close(1003, "Text messages required");
        return;
      }
      const message = Buffer.from(data);
      if (child.stdin.writableLength + message.length > MAX_BUFFERED_BYTES) {
        fail(new Error("Expression service input buffer exceeded its limit"));
        return;
      }
      child.stdin.write(`Content-Length: ${message.length}\r\n\r\n`);
      child.stdin.write(message);
    });
    child.stdout.on("data", (chunk) => {
      buffer = Buffer.concat([buffer, chunk]);
      while (buffer.length) {
        const headerEnd = buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0) {
          if (buffer.length > MAX_HEADER_BYTES) {
            fail(new Error("Expression service sent an oversized header"));
          }
          return;
        }
        if (headerEnd > MAX_HEADER_BYTES) {
          fail(new Error("Expression service sent an oversized header"));
          return;
        }
        const header = buffer.subarray(0, headerEnd).toString("ascii");
        const match = /^Content-Length: ([0-9]+)$/i.exec(header);
        const length = match ? Number(match[1]) : NaN;
        if (!Number.isSafeInteger(length) || length > MAX_MESSAGE_BYTES) {
          fail(new Error("Expression service sent an invalid Content-Length"));
          return;
        }
        const end = headerEnd + 4 + length;
        if (buffer.length < end) {
          return;
        }
        if (socket.readyState === WebSocket.OPEN) {
          if (socket.bufferedAmount + length > MAX_BUFFERED_BYTES) {
            fail(
              new Error("Expression service output buffer exceeded its limit")
            );
            return;
          }
          socket.send(buffer.subarray(headerEnd + 4, end), { binary: false });
        }
        buffer = buffer.subarray(end);
      }
    });
  });

  await new Promise((resolve, reject) => {
    server.once("listening", resolve);
    server.once("error", reject);
  });
  server.on("error", onError);
  const address = server.address();
  return {
    url: `ws://127.0.0.1:${address.port}`,
    async close() {
      for (const socket of server.clients) {
        socket.terminate();
      }
      await new Promise((resolve, reject) => {
        server.close((error) => {
          if (error) {
            reject(error);
          } else {
            resolve();
          }
        });
      });
      await Promise.all(children);
    }
  };
}
