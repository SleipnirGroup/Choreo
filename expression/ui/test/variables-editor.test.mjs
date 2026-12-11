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
        entry: resolve("expression/ui/test/variables-editor-fixture.tsx"),
        name: "VariablesEditorFixture",
        formats: ["iife"]
      }
    }
  });
  browser = await chromium.launch({ headless: true });
  page = await browser.newPage();
  page.on("pageerror", (error) => console.error(error));
  await page.setContent("<div id='root'></div>");
  const bundle = Array.isArray(result) ? result[0] : result;
  const script = bundle.output.find((output) => output.type === "chunk");
  await page.addScriptTag({ content: script.code });
});

after(async () => {
  await browser?.close();
});

test("edits and applies invalid multiline drafts, tracks diagnostics, and handles external updates", async () => {
  const editor = page.getByRole("textbox", { name: "Variables" });
  assert.equal(await editor.getAttribute("aria-multiline"), "true");
  await editor.click();
  await page.keyboard.press("End");
  await page.keyboard.press("Enter");
  await page.keyboard.type("invalid = ");
  assert.equal(
    await page.getByTestId("source").textContent(),
    "first = 1\ninvalid = "
  );
  await page.keyboard.press("ControlOrMeta+Enter");
  assert.equal(
    await page.getByTestId("applied").textContent(),
    "first = 1\ninvalid = "
  );
  await page.keyboard.press("ControlOrMeta+z");
  assert.notEqual(
    await page.getByTestId("source").textContent(),
    "first = 1\ninvalid = "
  );
  await page.keyboard.press(
    process.platform === "darwin" ? "Meta+Shift+z" : "Control+y"
  );
  assert.equal(
    await page.getByTestId("source").textContent(),
    "first = 1\ninvalid = "
  );

  await page.getByRole("button", { name: "External" }).click();
  assert.equal(await page.getByTestId("source").textContent(), "😀 bad\nnext");
  assert.equal(await editor.textContent(), "😀 badnext");
  await page.getByRole("button", { name: "Diagnose" }).click();
  assert.equal(await editor.getAttribute("aria-invalid"), "true");
  assert.equal(
    await page.locator(".cm-variable-diagnostic").textContent(),
    "bad"
  );
  assert.equal(
    await page.getByLabel("Document diagnostics").locator("li").count(),
    2
  );
  await page.getByRole("button", { name: "Apply", exact: true }).click();
  assert.equal(await page.getByTestId("applied").textContent(), "😀 bad\nnext");

  const draftsBefore = await page.getByTestId("drafts").textContent();
  await editor.click();
  await page.keyboard.press("ControlOrMeta+z");
  assert.equal(await page.getByTestId("source").textContent(), "😀 bad\nnext");
  assert.equal(await page.getByTestId("drafts").textContent(), draftsBefore);
  await page.keyboard.type("x");
  assert.equal(await page.getByLabel("Document diagnostics").count(), 0);
  assert.equal(await page.locator(".cm-variable-diagnostic").count(), 0);
  await page.getByRole("button", { name: "Disable" }).click();
  assert.equal(await editor.getAttribute("aria-disabled"), "true");
  assert.equal(
    await page.getByRole("button", { name: "Apply", exact: true }).isDisabled(),
    true
  );
});

test("accepts completion edits and navigates constructor snippet arguments", async () => {
  const editor = page.getByRole("textbox", { name: "Variables" });
  await page.getByRole("button", { name: "Reset" }).click();
  await editor.click();
  await page.keyboard.type("Len");
  await expect(page.getByRole("option", { name: /Length/ })).toBeVisible();
  await page.keyboard.press("Tab");
  await expect(page.getByTestId("source")).toHaveText("Length");

  await editor.fill("target: Pose = Po");
  await page.keyboard.press("Control+Space");
  await expect(page.getByRole("option", { name: /Pose/ })).toBeVisible();
  await page.keyboard.press("Tab");
  await expect(page.getByTestId("source")).toHaveText(
    "target: Pose = Pose(0 m, 0 m)"
  );
  await page.getByRole("button", { name: "Refresh completion" }).click();
  await page.keyboard.type("2 m");
  await page.keyboard.press("Tab");
  await page.keyboard.type("3 m");
  await expect(page.getByTestId("source")).toHaveText(
    "target: Pose = Pose(2 m, 3 m)"
  );
  await editor.fill("slow");
  await page.keyboard.press("Control+Space");
  await page.waitForTimeout(100);
  await editor.fill("Len");
  await page.keyboard.press("Control+Space");
  await expect(page.getByRole("option", { name: /Length/ })).toBeVisible();
  await page.waitForTimeout(300);
  await expect(page.getByRole("option", { name: /slowResult/ })).toHaveCount(0);
  await editor.fill("failure");
  await page.keyboard.press("Control+Space");
  await expect(page.getByRole("alert")).toHaveText("Completion unavailable");
});

test("Tab accepts completion inside a snippet before advancing", async () => {
  const editor = page.getByRole("textbox", { name: "Variables" });
  await page.getByRole("button", { name: "Reset" }).click();
  await editor.fill("target: Pose = Po");
  await expect(page.getByRole("option", { name: /Pose/ })).toBeVisible();
  await page.keyboard.press("Tab");
  await expect(page.getByTestId("source")).toHaveText(
    "target: Pose = Pose(0 m, 0 m)"
  );
  await page.keyboard.type("Len");
  await expect(page.getByRole("option", { name: /Length/ })).toBeVisible();
  await page.keyboard.press("Tab");
  await expect(page.getByTestId("source")).toHaveText(
    "target: Pose = Pose(Length, 0 m)"
  );
  await page.keyboard.press("Tab");
  await page.keyboard.type("3 m");
  await expect(page.getByTestId("source")).toHaveText(
    "target: Pose = Pose(Length, 3 m)"
  );
  await page.keyboard.press("Shift+Tab");
  await expect
    .poll(() => editor.evaluate(() => document.getSelection().toString()))
    .toBe("Length");
});

test("Tab cannot apply a stale visible completion while refreshing", async () => {
  const editor = page.getByRole("textbox", { name: "Variables" });
  await page.getByRole("button", { name: "Reset" }).click();
  await editor.fill("Len");
  await expect(page.getByRole("option", { name: /Length/ })).toBeVisible();
  await page.keyboard.type("slow");
  await expect(page.locator(".cm-tooltip-autocomplete")).toHaveClass(
    /cm-tooltip-autocomplete-disabled/
  );
  await page.keyboard.press("Tab");
  await expect(page.getByTestId("source")).toHaveText("Lenslow");
  await expect(editor).toBeFocused();
  await expect(page.getByRole("option", { name: /slowResult/ })).toBeVisible();
  await page.keyboard.press("Tab");
  await expect(page.getByTestId("source")).toHaveText("LenslowResult");
  await page.keyboard.press("Escape");
  await page.keyboard.press("Tab");
  await expect(editor).not.toBeFocused();
});
