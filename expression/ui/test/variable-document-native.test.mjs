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
  "native service retains the last valid document while a draft has errors",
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
    await page.getByRole("combobox", { name: "Shape" }).selectOption("Pose");
    const components = page.getByText("Component editability");
    await expect(components).toBeVisible();
    await components.click();
    const yComponent = page.locator("details li").filter({ hasText: /^y:/ });
    await expect(yComponent).toContainText("y: 2 ");
    const expression = page.getByRole("textbox", {
      name: "Expression",
      exact: true
    });
    await expression.fill("Polygon(Rectangle(4 m, 2 m))");
    await expect(
      page.getByRole("img", { name: "Geometry editor" })
    ).toHaveAttribute(
      "data-analyzed-expression",
      "Polygon(Rectangle(4 m, 2 m))"
    );
    await expect(
      page.locator('[data-geometry-handle="Geometry x size"]')
    ).toBeVisible();
    await expect(
      page.locator('[data-geometry-handle="Geometry y size"]')
    ).toBeVisible();
    await expect(page.locator('[data-geometry-handle^="Vertex "]')).toHaveCount(
      0
    );
    await page.locator('[data-geometry-handle="Geometry x size"]').focus();
    await page.keyboard.press("ArrowRight");
    await expect(expression).toHaveText("Polygon(Rectangle(4.2 m, 2 m))");
    await expression.fill("Pose(3 m, width, 30 deg)");
    await expect(yComponent).toContainText("y: 2 ");
    await page
      .getByRole("textbox", { name: "Variables" })
      .fill("broken: Length = missing;\nwidth: Length = 4 m;");
    await expect(status).toHaveText(
      "Invalid document; using last valid variables."
    );
    await expect(yComponent).toContainText("y: 2 ");
    await expect(page.getByLabel("Document diagnostics")).toBeVisible();
    const editor = page.getByRole("textbox", { name: "Variables" });
    await editor.fill("width: Length = 4 m;");
    await expect(status).toHaveText("Variables updated.");
    await expect(yComponent).toContainText("y: 4 ");
    await editor.fill("width: Length = 4 m;\nheight");
    await expect(
      page.getByRole("option", { name: /height: Number = 0;/ })
    ).toBeVisible();
    await page.keyboard.press("Tab");
    await expect(editor).toContainText("height: Number = 0;");
    await page.keyboard.type("Length");
    await page.keyboard.press("Tab");
    await page.keyboard.type("3 m");
    await page.keyboard.press("Tab");
    await expect(editor).toContainText("height: Length = 3 m;");
    await expect(status).toHaveText("Variables updated.");
    await editor.fill("width: Length = 2 m\nbad: Length = 1 + * 2;");
    await expect(status).toHaveText(
      "Invalid document; using last valid variables."
    );
    await expect(page.getByLabel("Document diagnostics")).toContainText(
      "Expected ';' after declaration"
    );
    await expect
      .poll(async () => [
        ...new Set(
          await editor.locator(".cm-variable-diagnostic").allTextContents()
        )
      ])
      .toEqual(["bad", "*"]);
    await editor.fill("distance: Length = width;\nwidth: Length = 4 m;");
    await expect(status).toHaveText(
      "Invalid document; using last valid variables."
    );
    await expect(page.getByLabel("Document diagnostics")).toContainText(
      "declaration must appear before it is referenced"
    );
    await expect(yComponent).toContainText("y: 4 ");
    await editor.fill(
      "namespace field {\n  track: Length = 4 m;\n  height: Length = field.tra"
    );
    await expect(status).toHaveText(
      "Invalid document; using last valid variables."
    );
    await expect(
      page.getByRole("option", { name: /field\.track/ })
    ).toBeVisible();
    await page.keyboard.press("Tab");
    await expect(editor).toContainText("height: Length = field.track");
    await editor.fill('speed: Quantity("met');
    await page.keyboard.press("Control+Space");
    await expect(page.getByRole("option", { name: /meter/ })).toBeVisible();
    await page.keyboard.press("Tab");
    await expect(editor).toContainText('speed: Quantity("meter');
    await editor.fill(
      "width = 2 m;\norigin = Pose(width, 0 m);\nexplicit: Time = 2 s;"
    );
    await expect(status).toHaveText("Variables updated.");
    await expect(editor.locator(".cm-variable-type-hint")).toHaveCount(2);
    await expect(editor.locator('[data-label=": Length"]')).toHaveCount(1);
    await expect(editor.locator('[data-label=": Pose"]')).toHaveCount(1);
    await expect(editor).toContainText("width = 2 m;");
    await editor.fill(
      "width = 2 s;\norigin = Pose(width, 0 m);\nexplicit: Time = 2 s;"
    );
    await expect(status).toHaveText(
      "Invalid document; using last valid variables."
    );
    await expect(editor.locator(".cm-variable-type-hint")).toHaveCount(0);
    await editor.fill("width = 2 s;\norigin = Pose(0 m, 0 m);");
    await expect(status).toHaveText("Variables updated.");
    await expect(editor.locator('[data-label=": Time"]')).toHaveCount(1);
    await expect(editor.locator('[data-label=": Pose"]')).toHaveCount(1);
  }
);
