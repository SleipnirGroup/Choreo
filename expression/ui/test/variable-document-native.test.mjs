import { after, test } from "node:test";
import { createServer } from "node:http";
import { resolve } from "node:path";
import { chromium, expect } from "@playwright/test";
import { build } from "vite";
import { startExpressionWebSocketServer } from "../../service/websocket/src/index.mjs";

const executable = process.env.EXPRESSION_SERVICE_BIN;
let browser;
let web;
let host;

after(async () => {
  await browser?.close();
  await host?.close();
  if (web) await new Promise((resolve) => web.close(resolve));
});

test(
  "native service publishes valid variables from a document with errors",
  { skip: !executable && "Set EXPRESSION_SERVICE_BIN to the native server" },
  async () => {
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
    web = createServer((request, response) => {
      response.writeHead(200, { "content-type": "text/html" });
      response.end("<div id='root'></div>");
    });
    await new Promise((resolve) => web.listen(0, "127.0.0.1", resolve));
    const origin = `http://127.0.0.1:${web.address().port}`;
    host = await startExpressionWebSocketServer({
      executable,
      allowedOrigins: [origin],
      port: 0
    });
    browser = await chromium.launch({ headless: true });
    const page = await browser.newPage();
    await page.goto(`${origin}/?service=${encodeURIComponent(host.url)}`);
    const bundle = Array.isArray(result) ? result[0] : result;
    await page.addScriptTag({
      content: bundle.output.find((output) => output.type === "chunk").code
    });

    const status = page.getByRole("status", {
      name: "Variable document status"
    });
    try {
      await expect(status).toHaveText("Variables updated.");
    } catch (error) {
      const serviceError = await page.getByRole("alert").allTextContents();
      throw new Error(
        `${error.message}\nService error: ${serviceError.join("; ")}`
      );
    }
    await page
      .getByRole("combobox", { name: "Shape" })
      .selectOption("Distance");
    const preview = page.getByRole("status", { name: "Expression preview" });
    await expect(preview).toContainText("3");
    await page
      .getByRole("textbox", { name: "Variables" })
      .fill("Length broken = missing;\nLength width = 4 m;");
    await expect(status).toHaveText("Variables updated with diagnostics.");
    await expect(preview).toContainText("5");
    await expect(page.getByLabel("Document diagnostics")).toBeVisible();
    const editor = page.getByRole("textbox", { name: "Variables" });
    await editor.fill(
      "namespace field {\n  Length track = 4 m;\n  Length height = tra"
    );
    await expect(status).toHaveText("Variables updated with diagnostics.");
    await page.keyboard.press("Control+Space");
    await expect(page.getByRole("option", { name: /track/ })).toBeVisible();
    await page.keyboard.press("Tab");
    await expect(editor).toContainText("Length height = track");
  }
);
