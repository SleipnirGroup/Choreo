import assert from "node:assert/strict";
import test from "node:test";
import { WebSocket } from "ws";
import { startExpressionWebSocketServer } from "../src/index.mjs";

test("rejects WebSocket connections from unapproved origins", async () => {
  const errors = [];
  const server = await startExpressionWebSocketServer({
    executable: "unused",
    allowedOrigins: ["http://localhost:3000"],
    onError: (error) => errors.push(error.message)
  });
  try {
    const socket = new WebSocket(server.url, {
      origin: "http://untrusted.test"
    });
    const error = await new Promise((resolve) => socket.once("error", resolve));
    assert.match(error.message, /401/);
    assert.deepEqual(errors, []);
  } finally {
    await server.close();
  }
});

test("requires an explicit allowed browser origin", async () => {
  await assert.rejects(
    startExpressionWebSocketServer({
      executable: "unused",
      allowedOrigins: []
    }),
    /allowed browser origin/
  );
});
