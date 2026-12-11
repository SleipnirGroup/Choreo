import { expect, test as base } from "@playwright/test";
import { createServer } from "vite";
import { fileURLToPath } from "node:url";
import { startExpressionWebSocketServer } from "../../expression/service/websocket/src/index.mjs";

const test = base.extend({
  demoUrl: async ({}, use, testInfo) => {
    const executable = process.env.EXPRESSION_SERVICE_BIN;
    test.skip(!executable, "Set EXPRESSION_SERVICE_BIN to the native server");
    const vite = await createServer({
      configFile: false,
      root: fileURLToPath(new URL("../../expression/ui/demo", import.meta.url)),
      cacheDir: testInfo.outputPath("vite-cache"),
      esbuild: { jsx: "automatic" },
      server: { host: "127.0.0.1", port: 0 }
    });
    await vite.listen();
    const origin = `http://127.0.0.1:${vite.httpServer.address().port}`;
    const errors = [];
    const service = await startExpressionWebSocketServer({
      executable,
      allowedOrigins: [origin],
      onError: (error) => errors.push(error.message)
    });
    try {
      await use(
        `${origin}/editor.html?service=${encodeURIComponent(service.url)}`
      );
    } finally {
      await service.close();
      await vite.close();
    }
    expect(errors).toEqual([]);
  }
});

test("the editor demo provides local assistance and saves edits", async ({
  page,
  demoUrl
}) => {
  await page.goto(demoUrl);
  await expect(page.getByText("Connected", { exact: true })).toBeVisible();
  const editor = page.getByRole("textbox", { name: "Expression", exact: true });
  await expect(editor.locator(".cm-expression-function")).toHaveText("Pose");
  await expect(editor.locator(".cm-expression-hint")).toHaveCount(3);
  await expect(editor).not.toBeFocused();
  await editor.focus();
  const caretContrast = await editor.evaluate((content) => {
    const color = (value) => value.match(/\d+/g).slice(0, 3).map(Number);
    const luminance = (rgb) => {
      const linear = rgb.map((channel) => {
        const value = channel / 255;
        return value <= 0.04045
          ? value / 12.92
          : ((value + 0.055) / 1.055) ** 2.4;
      });
      return 0.2126 * linear[0] + 0.7152 * linear[1] + 0.0722 * linear[2];
    };
    const caret = luminance(color(getComputedStyle(content).caretColor));
    const background = luminance(
      color(getComputedStyle(content.closest(".cm-editor")).backgroundColor)
    );
    return (
      (Math.max(caret, background) + 0.05) /
      (Math.min(caret, background) + 0.05)
    );
  });
  expect(caretContrast).toBeGreaterThanOrEqual(4.5);
  await editor.press("End");
  await page.keyboard.insertText(".");
  await expect(page.getByRole("alert")).toContainText("Incomplete dot access");
  await page.waitForTimeout(200);
  await expect(editor.locator(".cm-expression-hint")).toHaveCount(3);
  await editor.blur();
  await expect(editor.locator(".cm-expression-hint")).toHaveCount(3);
  await editor.focus();
  await editor.press("End");
  await editor.press("Backspace");
  await editor.press("Home");
  for (let index = 0; index < 5; index += 1) {
    await editor.press("ArrowRight");
  }
  await editor.evaluate((element) => {
    window.hintDisappearances = 0;
    window.hintObserver = new MutationObserver(() => {
      if (element.querySelectorAll(".cm-expression-hint").length < 3) {
        window.hintDisappearances += 1;
      }
    });
    window.hintObserver.observe(element, { childList: true, subtree: true });
  });
  for (let index = 0; index < 3; index += 1) {
    await editor.press("Shift+ArrowRight");
  }
  await editor.press("Backspace");
  await page.waitForTimeout(150);
  await expect(editor.locator(".cm-expression-hint")).toHaveCount(3);
  await page.keyboard.insertText("1 m");
  await page.waitForTimeout(150);
  await editor.press("Home");
  for (let index = 0; index < 6; index += 1) {
    await editor.press("ArrowRight");
  }
  await page.keyboard.insertText("2");
  await page.waitForTimeout(150);
  await page.keyboard.insertText("3");
  await page.waitForTimeout(150);
  await expect(editor.locator(".cm-expression-hint")).toHaveCount(3);
  expect(await page.evaluate(() => window.hintDisappearances)).toBe(0);
  await page.evaluate(() => window.hintObserver.disconnect());

  await editor.press("Control+A");
  await page.keyboard.insertText("P");
  await expect(
    page.getByRole("option", {
      name: "Pose(x: Length, y: Length, heading: Angle)"
    })
  ).toBeVisible();
  await page.evaluate(() => {
    const panel = document.querySelector(".cm-tooltip-autocomplete");
    window.panelDisappearances = 0;
    window.panelObserver = new MutationObserver(() => {
      if (!panel.isConnected) window.panelDisappearances += 1;
    });
    window.panelObserver.observe(document.body, {
      childList: true,
      subtree: true
    });
  });
  for (const character of ["o", "s"]) {
    await page.keyboard.insertText(character);
    await expect(page.locator(".cm-tooltip-autocomplete")).not.toHaveClass(
      /cm-tooltip-autocomplete-disabled/
    );
    await expect(editor).not.toHaveAttribute("aria-busy", "true");
    await expect(
      page.getByRole("option", {
        name: "Pose(x: Length, y: Length, heading: Angle)"
      })
    ).toBeEnabled();
  }
  expect(await page.evaluate(() => window.panelDisappearances)).toBe(0);
  await page.evaluate(() => window.panelObserver.disconnect());
  await editor.press("Enter");
  await expect(editor).toHaveText("Pose(0 m, 0 m, 0 rad)");
  await expect
    .poll(() => editor.evaluate(() => document.getSelection().toString()))
    .toBe("0 m");
  await page.keyboard.insertText("1 m");
  await editor.blur();
  await expect(page.locator("output")).toHaveText("Pose(1 m, 0 m, 0 rad)");

  await editor.focus();
  await editor.press("Control+A");
  await page.keyboard.insertText('1 + "hello');
  await expect(page.getByRole("alert")).toContainText("Unclosed quoted string");
  await expect(editor.locator(".cm-expression-diagnostic")).toHaveText(
    '"hello'
  );
  await editor.press("Control+A");
  await page.keyboard.insertText("width + missing");
  await expect(editor.locator(".cm-expression-diagnostic")).toHaveText(
    "missing"
  );
  await expect(page.getByRole("alert")).toContainText(
    "unknown expression identifier"
  );
  await editor.press("Control+A");
  await page.keyboard.insertText("Pose(1 m, width, 45 deg).ew");
  await expect(page.getByRole("alert")).toContainText(
    "unknown expression identifier: ew"
  );
  await expect(editor.locator(".cm-expression-diagnostic")).toHaveText("ew");
  await editor.evaluate((element) => {
    window.diagnosticDisappearances = 0;
    window.diagnosticObserver = new MutationObserver(() => {
      if (!element.querySelector(".cm-expression-diagnostic")) {
        window.diagnosticDisappearances += 1;
      }
    });
    window.diagnosticObserver.observe(element, {
      childList: true,
      subtree: true
    });
  });
  await editor.press("End");
  await page.keyboard.insertText("x");
  await expect(editor.locator(".cm-expression-diagnostic")).toHaveCount(1);
  await expect(page.getByRole("alert")).toContainText(
    "unknown expression identifier: ewx"
  );
  await expect(editor.locator(".cm-expression-diagnostic")).toHaveText("ewx");
  await editor.blur();
  await expect(editor.locator(".cm-expression-diagnostic")).toHaveText("ewx");
  expect(await page.evaluate(() => window.diagnosticDisappearances)).toBe(0);
  await page.evaluate(() => window.diagnosticObserver.disconnect());
  await editor.focus();
  await editor.press("Control+A");
  await page.keyboard.insertText("width + 1 m");
  await expect(editor.locator(".cm-expression-diagnostic")).toHaveCount(0);
  await expect(
    page.getByRole("status", { name: "Expression preview" })
  ).toContainText("Preview (Quantity, meter): 3");
  await editor.blur();
  await expect(page.locator("output")).toHaveText("width + 1 m");
});
