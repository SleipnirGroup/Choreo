import assert from "node:assert/strict";
import { test } from "node:test";
import { ExpressionLanguageClient } from "../src/index.ts";

test(
  "document updates serialize with other context changes and convert ranges",
  { timeout: 5000 },
  async () => {
    const originalWebSocket = globalThis.WebSocket;
    const requests = [];
    let releaseDocument;
    let documentReceived;
    const received = new Promise((resolve) => {
      documentReceived = resolve;
    });
    class Socket extends EventTarget {
      static OPEN = 1;
      readyState = 0;

      constructor() {
        super();
        queueMicrotask(() => {
          this.readyState = Socket.OPEN;
          this.dispatchEvent(new Event("open"));
        });
      }

      send(input) {
        const request = JSON.parse(input);
        if (request.id === undefined) return;
        requests.push(request.method);
        const respond = (result) =>
          this.dispatchEvent(
            new MessageEvent("message", {
              data: JSON.stringify({ jsonrpc: "2.0", id: request.id, result })
            })
          );

        if (request.method === "expression/setVariableDocument") {
          releaseDocument = () =>
            respond({
              diagnostics: [{ message: "Invalid", start: 4, end: 5 }]
            });
          documentReceived();
        } else {
          queueMicrotask(() => respond({}));
        }
      }

      close() {
        this.readyState = 3;
        this.dispatchEvent(new Event("close"));
      }
    }
    globalThis.WebSocket = Socket;
    const client = new ExpressionLanguageClient(() => "ws://localhost");
    try {
      const signal = new AbortController().signal;
      const document = client.setVariableDocument("😀x", signal);
      await received;
      const replacement = client.setVariables([], signal);
      await new Promise((resolve) => setTimeout(resolve, 0));
      assert.deepEqual(requests, [
        "initialize",
        "expression/setVariableDocument"
      ]);
      releaseDocument();
      assert.deepEqual(await document, [
        { message: "Invalid", start: 2, end: 3 }
      ]);
      await replacement;
      assert.deepEqual(requests, [
        "initialize",
        "expression/setVariableDocument",
        "expression/setVariables"
      ]);
    } finally {
      client.dispose();
      globalThis.WebSocket = originalWebSocket;
    }
  }
);

test("reconnect restores the last published document", async () => {
  const originalWebSocket = globalThis.WebSocket;
  const sockets = [];
  class Socket extends EventTarget {
    static OPEN = 1;
    readyState = 0;
    requests = [];

    constructor() {
      super();
      sockets.push(this);
      queueMicrotask(() => {
        this.readyState = Socket.OPEN;
        this.dispatchEvent(new Event("open"));
      });
    }

    send(input) {
      const request = JSON.parse(input);
      if (request.id === undefined) return;
      this.requests.push(request);
      const result =
        request.method === "expression/setVariableDocument"
          ? {
              diagnostics: request.params.source.startsWith("broken")
                ? [{ message: "Invalid", start: 0, end: 6 }]
                : []
            }
          : request.method === "expression/catalog"
            ? { variables: {}, units: {}, types: {}, functions: [] }
            : {};
      queueMicrotask(() =>
        this.dispatchEvent(
          new MessageEvent("message", {
            data: JSON.stringify({ jsonrpc: "2.0", id: request.id, result })
          })
        )
      );
    }

    close() {
      this.readyState = 3;
      this.dispatchEvent(new Event("close"));
    }
  }
  globalThis.WebSocket = Socket;
  const client = new ExpressionLanguageClient(() => "ws://localhost");
  try {
    const signal = new AbortController().signal;
    await client.setVariableDocument("width: Length = 2 m;", signal);
    const catalog = await client.getCatalog(signal);
    assert.deepEqual(
      await client.setVariableDocument("broken: Length = missing;", signal),
      [{ message: "Invalid", start: 0, end: 6 }]
    );
    assert.equal(await client.getCatalog(signal), catalog);
    sockets[0].close();
    await client.getCatalog(signal);
    assert.deepEqual(
      sockets[1].requests.map(({ method }) => method),
      ["initialize", "expression/setVariableDocument", "expression/catalog"]
    );
    assert.equal(sockets[1].requests[1].params.source, "width: Length = 2 m;");
  } finally {
    client.dispose();
    globalThis.WebSocket = originalWebSocket;
  }
});

test("a rejected document update does not block later updates", async () => {
  const originalWebSocket = globalThis.WebSocket;
  let documentRequests = 0;
  class Socket extends EventTarget {
    static OPEN = 1;
    readyState = 0;

    constructor() {
      super();
      queueMicrotask(() => {
        this.readyState = Socket.OPEN;
        this.dispatchEvent(new Event("open"));
      });
    }

    send(input) {
      const request = JSON.parse(input);
      if (request.id === undefined) return;
      const rejected =
        request.method === "expression/setVariableDocument" &&
        ++documentRequests === 1;
      const response = rejected
        ? { error: { message: "Invalid request" } }
        : {
            result:
              request.method === "expression/setVariableDocument"
                ? { diagnostics: [] }
                : {}
          };
      queueMicrotask(() =>
        this.dispatchEvent(
          new MessageEvent("message", {
            data: JSON.stringify({
              jsonrpc: "2.0",
              id: request.id,
              ...response
            })
          })
        )
      );
    }

    close() {
      this.readyState = 3;
      this.dispatchEvent(new Event("close"));
    }
  }
  globalThis.WebSocket = Socket;
  const client = new ExpressionLanguageClient(() => "ws://localhost");
  try {
    const signal = new AbortController().signal;
    const first = client.setVariableDocument("first", signal);
    const second = client.setVariableDocument("second", signal);
    await assert.rejects(first, /Invalid request/);
    assert.deepEqual(await second, []);
    assert.equal(documentRequests, 2);
  } finally {
    client.dispose();
    globalThis.WebSocket = originalWebSocket;
  }
});
