import assert from "node:assert/strict";
import { after, before, test } from "node:test";
import { resolve } from "node:path";
import { chromium, expect } from "@playwright/test";
import { build } from "vite";

let browser;
let page;
const state = async () =>
  JSON.parse(await page.getByTestId("state").textContent());
const count = () => page.evaluate(() => window.variableDocumentCalls.length);

before(async () => {
  const result = await build({
    configFile: false,
    logLevel: "silent",
    define: { "process.env.NODE_ENV": JSON.stringify("production") },
    build: {
      write: false,
      minify: false,
      lib: {
        entry: resolve("expression/ui/test/variable-document-hook-fixture.tsx"),
        name: "VariablesHookFixture",
        formats: ["iife"]
      }
    }
  });
  browser = await chromium.launch({ headless: true });
  page = await browser.newPage();
  await page.setContent("<div id='root'></div>");
  const bundle = Array.isArray(result) ? result[0] : result;
  await page.addScriptTag({
    content: bundle.output.find((output) => output.type === "chunk").code
  });
});

after(async () => {
  await browser?.close();
});

test("keeps revisions and provider generations fresh and retries errors", async () => {
  await expect.poll(count).toBe(1);
  await page.evaluate(() => window.variableDocumentCalls[0].resolve([]));
  await expect.poll(async () => (await state()).published).toBe(true);

  await page.getByRole("button", { name: "Change delay" }).click();
  await page.waitForTimeout(100);
  assert.equal(await count(), 1);
  assert.equal((await state()).published, true);

  await page.getByRole("button", { name: "Second provider" }).click();
  await expect.poll(count).toBe(2);
  await page.getByRole("button", { name: "First provider" }).click();
  await expect.poll(count).toBe(3);
  assert.equal((await state()).updating, true);
  assert.equal((await state()).published, false);
  await page.evaluate(() =>
    window.variableDocumentCalls[1].resolve([
      { message: "Stale", start: 0, end: 1 }
    ])
  );
  assert.equal((await state()).updating, true);
  await page.evaluate(() => window.variableDocumentCalls[2].resolve([]));
  await expect.poll(async () => (await state()).published).toBe(true);

  await page.getByRole("button", { name: "Update once" }).click();
  await expect.poll(count).toBe(4);
  await page.getByRole("button", { name: "Update again" }).click();
  await expect.poll(count).toBe(5);
  assert.equal(
    await page.evaluate(() => window.variableDocumentCalls[3].signal.aborted),
    true
  );
  await page.evaluate(() =>
    window.variableDocumentCalls[3].reject(new Error("Stale failure"))
  );
  assert.equal((await state()).updating, true);
  await page.evaluate(() =>
    window.variableDocumentCalls[4].reject(new Error("Current failure"))
  );
  await expect.poll(async () => (await state()).error).toBe("Current failure");
  const revision = (await state()).revision;
  await page.getByRole("button", { name: "Retry" }).click();
  await expect.poll(count).toBe(6);
  assert.equal((await state()).revision, revision + 1);
  await page.evaluate(() => window.variableDocumentCalls[5].resolve([]));
  await expect.poll(async () => (await state()).published).toBe(true);

  await page.getByRole("button", { name: "Update once" }).click();
  await expect.poll(count).toBe(7);
  await page.evaluate(() =>
    window.variableDocumentCalls[6].resolve([
      { message: "Invalid", start: 0, end: 1 }
    ])
  );
  await expect.poll(async () => (await state()).updating).toBe(false);
  assert.equal((await state()).published, false);
  assert.equal((await state()).hasPublished, true);
  await page.getByRole("button", { name: "Retry" }).click();
  await expect.poll(count).toBe(8);
  await page.evaluate(() => window.variableDocumentCalls[7].resolve([]));
  await expect.poll(async () => (await state()).published).toBe(true);

  await page.getByRole("button", { name: "Failing provider" }).click();
  await expect
    .poll(async () => (await state()).error)
    .toBe("Synchronous failure");
  await page.getByRole("button", { name: "Second provider" }).click();
  await expect.poll(count).toBe(9);
  await page.evaluate(() =>
    window.variableDocumentCalls[8].resolve([
      { message: "Invalid initial document", start: 0, end: 1 }
    ])
  );
  await expect.poll(async () => (await state()).updating).toBe(false);
  assert.equal((await state()).published, false);
  assert.equal((await state()).hasPublished, false);
});

test("publishes host-owned edits and undo without accepting stale results", async () => {
  await page.getByRole("button", { name: "Controlled mode" }).click();
  await expect.poll(count).toBe(10);
  await page.evaluate(() => window.variableDocumentCalls[9].resolve([]));
  await expect.poll(async () => (await state()).published).toBe(true);

  await page.getByRole("button", { name: "Edit host source" }).click();
  await expect.poll(count).toBe(11);
  assert.equal((await state()).source, "width: Length = 3 m;");
  assert.equal((await state()).published, false);
  assert.equal((await state()).hasPublished, true);

  await page.getByRole("button", { name: "Undo host source" }).click();
  await expect.poll(count).toBe(12);
  assert.equal(
    await page.evaluate(() => window.variableDocumentCalls[10].signal.aborted),
    true
  );
  await page.evaluate(() =>
    window.variableDocumentCalls[10].resolve([
      { message: "Stale", start: 0, end: 1 }
    ])
  );
  assert.equal((await state()).updating, true);
  await page.evaluate(() => window.variableDocumentCalls[11].resolve([]));
  await expect.poll(async () => (await state()).published).toBe(true);
  assert.equal((await state()).revision, 3);

  await page.getByRole("button", { name: "Retry publication" }).click();
  await expect.poll(count).toBe(13);
  assert.equal((await state()).published, false);
  await page.evaluate(() => window.variableDocumentCalls[12].resolve([]));
  await expect.poll(async () => (await state()).published).toBe(true);
  assert.equal((await state()).revision, 3);
});
