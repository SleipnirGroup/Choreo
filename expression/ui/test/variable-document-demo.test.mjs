import assert from "node:assert/strict";
import { after, before, test } from "node:test";
import { resolve } from "node:path";
import { chromium, expect } from "@playwright/test";
import { build } from "vite";

let browser;
let page;

before(async () => {
  const result = await build({
    configFile: false,
    logLevel: "silent",
    define: { "process.env.NODE_ENV": JSON.stringify("production") },
    build: {
      write: false,
      minify: false,
      lib: {
        entry: resolve("expression/ui/demo/main.tsx"),
        name: "VariablesDemo",
        formats: ["iife"]
      }
    }
  });
  browser = await chromium.launch({ headless: true });
  page = await browser.newPage();
  await page.setContent("<div id='root'></div>");
  await page.evaluate(() => {
    const state = { requests: [], held: [], holdNext: true };
    window.mockService = state;
    class MockSocket extends EventTarget {
      static OPEN = 1;
      readyState = 0;
      constructor() {
        super();
        setTimeout(() => {
          this.readyState = 1;
          this.dispatchEvent(new Event("open"));
        }, 0);
      }
      send(data) {
        const request = JSON.parse(data);
        if (request.id === undefined) return;
        state.requests.push(request);
        const reply = (result, error) =>
          this.dispatchEvent(
            new MessageEvent("message", {
              data: JSON.stringify({
                jsonrpc: "2.0",
                id: request.id,
                ...(error ? { error: { message: error } } : { result })
              })
            })
          );
        if (request.method === "expression/setVariableDocument") {
          const source = request.params.source;
          const missing = source.indexOf("missing");
          const syntax = source.indexOf("= ;");
          const diagnostics =
            missing < 0 && syntax < 0
              ? []
              : [
                  {
                    message:
                      missing < 0 ? "Missing expression" : "Unknown variable",
                    start: new TextEncoder().encode(
                      source.slice(0, missing < 0 ? syntax : missing)
                    ).length,
                    end: new TextEncoder().encode(
                      source.slice(
                        0,
                        missing < 0 ? syntax + 3 : missing + "missing".length
                      )
                    ).length
                  }
                ];
          if (source.includes("hold") && state.holdNext) {
            state.holdNext = false;
            state.held.push({
              resolve: () =>
                reply({
                  diagnostics: [{ message: "Stale", start: 0, end: 1 }]
                }),
              reject: () => reply(null, "Stale connection failure")
            });
          } else if (source.includes("fail")) {
            setTimeout(() => reply(null, "Document update failed"), 0);
          } else {
            setTimeout(() => reply({ diagnostics }), 0);
          }
        } else if (request.method === "expression/catalog") {
          setTimeout(
            () =>
              reply({
                variables: {
                  width: { name: "Quantity", dimension: { meter: 1 } }
                },
                units: { m: { name: "Quantity", dimension: { meter: 1 } } },
                types: {
                  Length: { name: "Quantity", dimension: { meter: 1 } }
                },
                functions: []
              }),
            0
          );
        } else if (request.method === "expression/analyze") {
          setTimeout(() => reply({ status: "valid", dependencies: [] }), 0);
        } else if (request.method === "expression/analyzeGeometryHandles") {
          setTimeout(
            () =>
              reply({
                handleId: "handle",
                type: "Rectangle",
                representation: "standard",
                components: [
                  "center.x",
                  "center.y",
                  "center.heading",
                  "size.x",
                  "size.y"
                ].map((id) => ({
                  id,
                  value: 1,
                  editable: true,
                  reason: ""
                })),
                canInsertVertex: false
              }),
            0
          );
        } else {
          setTimeout(() => reply({}), 0);
        }
      }
      close() {
        this.readyState = 3;
        this.dispatchEvent(new Event("close"));
      }
    }
    window.WebSocket = MockSocket;
  });

  const bundle = Array.isArray(result) ? result[0] : result;
  const script = bundle.output.find((output) => output.type === "chunk");
  await page.addScriptTag({ content: script.code });
});

after(async () => {
  await browser?.close();
});

test("publishes live revisions, reports current diagnostics, and refreshes geometry", async () => {
  const editor = page.getByRole("textbox", { name: "Variables" });
  const status = page.getByRole("status", { name: "Variable document status" });
  const geometry = page.getByRole("img", { name: "Geometry editor" });
  await expect(status).toHaveText("Variables updated.");
  await expect(geometry).toHaveAttribute(
    "data-analyzed-expression",
    "Rectangle(Pose(3 m, width, 30 deg), 3 m, 2 m)"
  );
  const geometryRequests = () =>
    page.evaluate(
      () =>
        window.mockService.requests.filter(
          (request) => request.method === "expression/analyzeGeometryHandles"
        ).length
    );
  const initialGeometryRequests = await geometryRequests();

  await editor.fill("broken: Length = ;\nwidth: Length = 4 m;");
  await expect(editor).toHaveAttribute("aria-invalid", "true");
  await expect(status).toHaveText(
    "Invalid document; using last valid variables."
  );
  await expect.poll(geometryRequests).toBeGreaterThan(initialGeometryRequests);

  await editor.fill("// hold\nwidth: Length = 5 m;");
  await expect(status).toHaveText("Updating variables...");
  await expect(geometry).toHaveAttribute("aria-busy", "true");
  await expect
    .poll(() => page.evaluate(() => window.mockService.held.length))
    .toBe(1);
  const latest = "// 😀\nbroken: Length = missing;\nwidth: Length = 6 m;";
  await editor.fill(latest);
  await page.evaluate(() => window.mockService.held.shift().resolve());
  await expect(status).toHaveText(
    "Invalid document; using last valid variables."
  );
  await expect(page.getByText("Unknown variable")).toBeVisible();
  await expect(page.getByText("Stale", { exact: true })).toHaveCount(0);
  await expect(page.locator(".cm-variable-diagnostic")).toHaveText("missing");
  const requests = await page.evaluate(() =>
    window.mockService.requests
      .filter((request) => request.method === "expression/setVariableDocument")
      .map((request) => request.params.source)
  );
  assert.equal(requests.at(-1), latest);

  await editor.fill("// fail\nwidth: Length = 2 m;");
  await expect(status).toHaveText("Variables update failed.");
  await expect(page.getByRole("alert")).toHaveText("Document update failed");
  await editor.fill("width: Length = 2 m;");
  await expect(status).toHaveText("Variables updated.");
  await expect(page.getByRole("alert")).toHaveCount(0);

  await page.evaluate(() => {
    window.mockService.holdNext = true;
  });
  await editor.fill("// hold\nwidth: Length = 3 m;");
  await expect
    .poll(() => page.evaluate(() => window.mockService.held.length))
    .toBe(1);
  const beforeReconnect = await geometryRequests();
  await page.getByRole("button", { name: "Connect" }).click();
  await expect(status).toHaveText("Variables updated.");
  await page.evaluate(() => window.mockService.held.shift().reject());
  await expect(page.getByRole("alert")).toHaveCount(0);
  await expect.poll(geometryRequests).toBeGreaterThan(beforeReconnect);
});

test("the demo supplies catalog completion to the document editor", async () => {
  const editor = page.getByRole("textbox", { name: "Variables" });
  await editor.fill("distance: Length = wid");
  await page.keyboard.press("Control+Space");
  await expect(page.getByRole("option", { name: /width/ })).toBeVisible();
  await page.keyboard.press("Tab");
  await expect(editor).toHaveText("distance: Length = width");
});
