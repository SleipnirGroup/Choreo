import { expect, test as base } from "@playwright/test";
import { createServer } from "vite";
import { fileURLToPath } from "node:url";
import { startExpressionWebSocketServer } from "../../expression/service/websocket/src/index.mjs";

const test = base.extend({
  fixtureUrl: async ({}, use, testInfo) => {
    const server = await createServer({
      configFile: false,
      root: fileURLToPath(new URL("./fixtures", import.meta.url)),
      esbuild: { jsx: "automatic" },
      cacheDir: testInfo.outputPath("vite-cache"),
      optimizeDeps: {
        noDiscovery: true,
        include: [
          "react",
          "react/jsx-runtime",
          "react/jsx-dev-runtime",
          "react-dom",
          "react-dom/client"
        ]
      },
      server: { host: "127.0.0.1", port: 0, strictPort: false }
    });
    await server.listen();
    try {
      const address = server.httpServer.address();
      await use(`http://127.0.0.1:${address.port}/expression-ui.html`);
    } finally {
      await server.close();
    }
  }
});

async function selectionRange(input) {
  return input.evaluate((element) => {
    const selection = document.getSelection();
    if (
      !selection ||
      !element.contains(selection.anchorNode) ||
      !element.contains(selection.focusNode)
    ) {
      return null;
    }
    const range = document.createRange();
    range.selectNodeContents(element);
    range.setEnd(selection.anchorNode, selection.anchorOffset);
    const anchor = range.toString().length;
    range.setEnd(selection.focusNode, selection.focusOffset);
    const head = range.toString().length;
    return [Math.min(anchor, head), Math.max(anchor, head)];
  });
}

const testCatalog = {
  variables: { width: { name: "Quantity", dimension: { meter: 1 } } },
  units: {
    m: { name: "Quantity", dimension: { meter: 1 } },
    rad: { name: "Quantity", dimension: { radian: 1 } }
  },
  types: {
    Length: { name: "Quantity", dimension: { meter: 1 } },
    Angle: { name: "Quantity", dimension: { radian: 1 } }
  },
  functions: [
    {
      name: "Pose",
      returnType: "Pose",
      parameterTypes: ["Length", "Length", "Angle"],
      parameterNames: ["x", "y", "heading"],
      variadic: false,
      isMethod: false
    },
    {
      name: "Pose",
      returnType: "Pose",
      parameterTypes: ["Translation", "Rotation"],
      parameterNames: ["translation", "rotation"],
      variadic: false,
      isMethod: false
    }
  ]
};

test.beforeEach(async ({ page, fixtureUrl }) => {
  await page.goto(fixtureUrl);
});

test("stale completion is aborted and cannot replace the latest response", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.fill("a");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(1);
  await input.fill("ab");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(2);
  expect(
    await page.evaluate(() => window.fixture.requests[0].signal.aborted)
  ).toBe(true);
  await page.evaluate(() => window.fixture.resolve(1, "current"));
  await expect(page.getByRole("option", { name: "current" })).toBeVisible();
  await page.evaluate(() => window.fixture.resolve(0, "stale"));
  await expect(page.getByRole("option", { name: "stale" })).toHaveCount(0);
});

test("suggestions remain visible but cannot be applied while refreshing", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("a");
  await expect
    .poll(() =>
      page.evaluate(() =>
        window.fixture.requests.some((r) => r.request.expression === "a")
      )
    )
    .toBe(true);
  const first = await page.evaluate(() =>
    window.fixture.requests.findIndex((r) => r.request.expression === "a")
  );
  await page.evaluate((index) => window.fixture.resolve(index, "old"), first);
  const panel = page.locator(".cm-tooltip-autocomplete");
  const oldOption = page.getByRole("option", { name: "old" });
  await expect(oldOption).toBeVisible();
  await page.keyboard.insertText("b");
  await expect(panel).toBeVisible();
  await expect(panel).toHaveClass(/cm-tooltip-autocomplete-disabled/);
  await expect(input).toHaveAttribute("aria-busy", "true");
  await oldOption.dispatchEvent("mousedown");
  await expect(input).toHaveText("ab");
  await input.press("Enter");
  await expect(input).toHaveText("ab");
  await expect(input).toBeFocused();
  await input.press("Tab");
  await expect(input).toHaveText("ab");
  await expect(input).toBeFocused();
  expect(await page.evaluate(() => window.fixture.commits)).toEqual([]);
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(first + 2);
  await page.keyboard.insertText("c");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(first + 3);
  await page.evaluate(
    (index) => window.fixture.resolve(index, "stale"),
    first + 1
  );
  await expect(panel).toHaveClass(/cm-tooltip-autocomplete-disabled/);
  await expect(page.getByRole("option", { name: "stale" })).toHaveCount(0);
  await page.evaluate(
    (index) =>
      window.fixture.resolveCompletion(index, {
        items: [
          {
            label: "current",
            kind: "Variable",
            detail: "",
            signatures: [],
            edit: { start: 0, end: 3, text: "current", cursor: 7 }
          }
        ],
        signatures: []
      }),
    first + 2
  );
  await expect(panel).not.toHaveClass(/cm-tooltip-autocomplete-disabled/);
  await expect(page.getByRole("option", { name: "current" })).toBeVisible();
  await input.press("Enter");
  await expect(input).toHaveText("current");
});

test("refreshing suggestions closes when new results are empty or dismissed", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("a");
  await expect
    .poll(() =>
      page.evaluate(() =>
        window.fixture.requests.some((r) => r.request.expression === "a")
      )
    )
    .toBe(true);
  const first = await page.evaluate(() =>
    window.fixture.requests.findIndex((r) => r.request.expression === "a")
  );
  await page.evaluate((index) => window.fixture.resolve(index, "old"), first);
  const panel = page.locator(".cm-tooltip-autocomplete");
  await expect(panel).toBeVisible();
  await page.keyboard.insertText("b");
  await expect(panel).toHaveClass(/cm-tooltip-autocomplete-disabled/);
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(first + 2);
  await page.evaluate(
    (index) =>
      window.fixture.resolveCompletion(index, { items: [], signatures: [] }),
    first + 1
  );
  await expect(panel).toHaveCount(0);
  await page.keyboard.insertText("c");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(first + 3);
  await page.evaluate(
    (index) => window.fixture.resolve(index, "new"),
    first + 2
  );
  await expect(panel).toBeVisible();
  await page.keyboard.insertText("d");
  await expect(panel).toHaveClass(/cm-tooltip-autocomplete-disabled/);
  await input.press("Escape");
  await expect(panel).toHaveCount(0);
  await expect(input).toHaveText("abcd");
});

test("a failed refresh removes stale suggestions and reports the error", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.fill("a");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(1);
  await page.evaluate(() => window.fixture.resolve(0, "old"));
  await expect(page.getByRole("option", { name: "old" })).toBeVisible();
  await input.press("End");
  await page.keyboard.insertText("b");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(2);
  await page.evaluate(() =>
    window.fixture.rejectCompletion(1, "Completion failed")
  );
  await expect(page.getByRole("alert")).toHaveText("Completion failed");
  await expect(page.getByRole("option", { name: "old" })).toHaveCount(0);
});

test("CodeMirror keyboard selection applies the chosen completion", async ({
  page,
  fixtureUrl
}) => {
  await page.goto(`${fixtureUrl}?value=`);
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.fill("a");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(1);
  await page.evaluate(() =>
    window.fixture.resolveCompletion(0, {
      items: ["first", "second"].map((label) => ({
        label,
        kind: "Variable",
        detail: "",
        signatures: [],
        edit: { start: 0, end: 1, text: label, cursor: label.length }
      })),
      signatures: []
    })
  );
  await expect(page.getByRole("option", { name: "first" })).toBeVisible();
  await input.press("ArrowDown");
  await expect(page.getByRole("option", { name: "second" })).toHaveAttribute(
    "aria-selected",
    "true"
  );
  await input.press("Tab");
  await expect(input).toHaveText("second");
});

test("Tab accepts a completion inside a snippet before advancing", async ({
  page,
  fixtureUrl
}) => {
  await page.goto(`${fixtureUrl}?value=`);
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.fill("P");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(1);
  await page.evaluate(() =>
    window.fixture.resolveCompletion(0, {
      items: [
        {
          label: "Pose",
          kind: "Constructor",
          detail: "",
          signatures: [],
          edit: {
            start: 0,
            end: 1,
            text: "Pose(0, 0)",
            cursor: 10,
            tabstops: [
              { index: 1, start: 5, end: 6 },
              { index: 2, start: 8, end: 9 }
            ]
          }
        }
      ],
      signatures: []
    })
  );
  await expect(page.getByRole("option", { name: "Pose" })).toBeVisible();
  await input.press("Tab");
  await expect(input).toHaveText("Pose(0, 0)");
  await input.pressSequentially("wid");
  await expect
    .poll(() =>
      page.evaluate(() =>
        window.fixture.requests.findIndex(
          ({ request }) => request.expression === "Pose(wid, 0)"
        )
      )
    )
    .toBeGreaterThanOrEqual(0);
  const index = await page.evaluate(() =>
    window.fixture.requests.findIndex(
      ({ request }) => request.expression === "Pose(wid, 0)"
    )
  );
  await page.evaluate(
    (requestIndex) =>
      window.fixture.resolveCompletion(requestIndex, {
        items: [
          {
            label: "width",
            kind: "Variable",
            detail: "",
            signatures: [],
            edit: { start: 5, end: 8, text: "width", cursor: 10 }
          }
        ],
        signatures: []
      }),
    index
  );
  await expect(page.getByRole("option", { name: "width" })).toBeVisible();
  await input.press("Tab");
  await expect(input).toHaveText("Pose(width, 0)");
  await input.press("Tab");
  await expect
    .poll(() => input.evaluate(() => document.getSelection().toString()))
    .toBe("0");
  await input.press("Shift+Tab");
  await expect
    .poll(() => input.evaluate(() => document.getSelection().toString()))
    .toBe("width");
});

test("deleting after dismissal requests fresh completion", async ({
  page,
  fixtureUrl
}) => {
  await page.goto(`${fixtureUrl}?value=`);
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.fill("ab");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(1);
  await page.evaluate(() => window.fixture.resolve(0, "old"));
  await expect(page.getByRole("option", { name: "old" })).toBeVisible();
  await input.press("Escape");
  await input.press("Backspace");
  await expect(input).toHaveText("a");
  await expect
    .poll(() =>
      page.evaluate(() =>
        window.fixture.requests.some(
          (request) => request.request.expression === "a"
        )
      )
    )
    .toBe(true);
  const index = await page.evaluate(() =>
    window.fixture.requests.findIndex(
      (request) => request.request.expression === "a"
    )
  );
  await page.evaluate(
    (requestIndex) => window.fixture.resolve(requestIndex, "new"),
    index
  );
  await expect(page.getByRole("option", { name: "new" })).toBeVisible();
});

test("Escape dismisses an empty manual completion before discarding the draft", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+Space");
  await expect
    .poll(() =>
      page.evaluate(() =>
        window.fixture.requests.some((request) => request.request.manual)
      )
    )
    .toBe(true);
  const index = await page.evaluate(() =>
    window.fixture.requests.findIndex((request) => request.request.manual)
  );
  await page.evaluate(
    (requestIndex) =>
      window.fixture.resolveCompletion(requestIndex, {
        items: [],
        signatures: []
      }),
    index
  );
  await expect(page.getByText("No suggestions")).toBeVisible();
  await input.press("Escape");
  await expect(page.getByText("No suggestions")).toHaveCount(0);
  await expect(input).toBeFocused();
});

test("provider changes close the old context and invalidate its requests", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.fill("a");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(1);
  await page.evaluate(() => document.querySelectorAll("button")[0].click());
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(2);
  expect(
    await page.evaluate(() => window.fixture.requests[0].signal.aborted)
  ).toBe(true);
  expect(await page.evaluate(() => window.fixture.closed)).toContain(0);
  await page.evaluate(() => window.fixture.resolve(0, "old-context"));
  await expect(page.getByRole("option", { name: "old-context" })).toHaveCount(
    0
  );
});

test("focusing and blurring does not dispose the active provider", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await expect(input).toBeFocused();
  expect(await page.evaluate(() => window.fixture.closed)).toEqual([]);
  await input.blur();
  expect(await page.evaluate(() => window.fixture.closed)).toEqual([]);
});

test("unmount closes the provider and aborts pending requests", async ({
  page
}) => {
  await page.getByRole("textbox", { name: "Test expression" }).fill("a");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(1);
  await page.evaluate(() => document.querySelectorAll("button")[1].click());
  expect(
    await page.evaluate(() => window.fixture.requests[0].signal.aborted)
  ).toBe(true);
  expect(await page.evaluate(() => window.fixture.closed)).toContain(0);
});

test("a rejected commit is displayed to the user", async ({ page }) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.fill("changed");
  await input.blur();
  await expect(page.getByRole("alert")).toHaveText("Expression was not saved.");
});

test("the editor accepts controlled updates and can be disabled", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await page.getByRole("button", { name: "Change value" }).click();
  await expect(input).toHaveText("updated");
  await page.getByRole("button", { name: "Toggle enabled" }).click();
  await expect(input).toHaveAttribute("aria-disabled", "true");
  await expect(input).toHaveAttribute("contenteditable", "false");
  await page.getByRole("button", { name: "Toggle enabled" }).click();
  await expect(input).toHaveAttribute("contenteditable", "true");
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("enabled");
  await expect(input).toHaveText("enabled");
});

test("the editor caret follows text color and supports a theme override", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.evaluate((element) => {
    element.style.color = "rgb(24, 40, 56)";
  });
  await expect(input).toHaveCSS("caret-color", "rgb(24, 40, 56)");
  await input.evaluate((element) => {
    element.style.setProperty("--expression-caret-color", "rgb(100, 110, 120)");
  });
  await expect(input).toHaveCSS("caret-color", "rgb(100, 110, 120)");
});

test("the editor keeps pasted expressions on one line", async ({ page }) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+A");
  await input.evaluate((element) => {
    const clipboardData = new DataTransfer();
    clipboardData.setData("text/plain", "one\r\ntwo\nthree");
    element.dispatchEvent(
      new ClipboardEvent("paste", {
        bubbles: true,
        cancelable: true,
        clipboardData
      })
    );
  });
  await expect(input).toHaveText("onetwothree");
  await expect
    .poll(() => page.evaluate(() => window.fixture.drafts.at(-1)))
    .toBe("onetwothree");
});

test("the editor supports undo after typing", async ({ page }) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("changed");
  await expect(input).toHaveText("changed");
  await input.press("Control+Z");
  await expect(input).toHaveText("initial");
});

test("the editor reports invalid parameter hint positions", async ({
  page,
  fixtureUrl
}) => {
  await page.goto(`${fixtureUrl}?invalidHints=1`);
  await page.getByRole("textbox", { name: "Test expression" }).focus();
  await expect(page.getByRole("alert")).toHaveText(
    "Invalid expression parameter hint."
  );
});

test("inlay hints remain visible without focus and track edits while updating", async ({
  page,
  fixtureUrl
}) => {
  const url = new URL(fixtureUrl);
  url.searchParams.set("deferredHints", "1");
  url.searchParams.set("value", "f(1, 2)");
  await page.goto(url.toString());
  const input = page.getByRole("textbox", { name: "Test expression" });
  const hints = input.locator(".cm-expression-hint");
  await expect(input).not.toBeFocused();
  await expect
    .poll(() => page.evaluate(() => window.fixture.hintRequests.length))
    .toBe(1);
  await input.focus();
  await input.blur();
  await page.evaluate(() =>
    window.fixture.resolveHints(0, [
      { position: 2, label: "first" },
      { position: 5, label: "second" }
    ])
  );
  await expect(hints).toHaveCount(2);
  await input.focus();
  await input.blur();
  await expect(hints).toHaveCount(2);
  expect(await page.evaluate(() => window.fixture.hintRequests.length)).toBe(1);

  await input.focus();
  await input.press("Home");
  await input.press("ArrowRight");
  await input.press("ArrowRight");
  await input.press("ArrowRight");
  await page.keyboard.insertText("0");
  await expect(input).toHaveText("f(10, 2)");
  await expect(hints).toHaveCount(2);
  expect(
    await input.evaluate((element) =>
      [...element.querySelectorAll(".cm-expression-hint")].map((hint) => {
        const range = document.createRange();
        range.selectNodeContents(element);
        range.setEndBefore(hint);
        return range.toString().length;
      })
    )
  ).toEqual([2, 6]);
  await expect
    .poll(() => page.evaluate(() => window.fixture.hintRequests.length))
    .toBe(2);

  await page.keyboard.insertText("1");
  await expect
    .poll(() => page.evaluate(() => window.fixture.hintRequests.length))
    .toBe(3);
  expect(
    await page.evaluate(() => window.fixture.hintRequests[1].signal.aborted)
  ).toBe(true);
  await page.evaluate(() =>
    window.fixture.resolveHints(1, [{ position: 0, label: "stale" }])
  );
  await expect(hints).toHaveCount(2);
  await expect(hints.first()).toHaveAttribute("data-label", "first:");
  await page.evaluate(() => window.fixture.resolveHints(2, []));
  await expect(hints).toHaveCount(0);
});

test("inlay hints are refreshed on context changes and cleared when disabled", async ({
  page,
  fixtureUrl
}) => {
  await page.goto(`${fixtureUrl}?deferredHints=1`);
  const input = page.getByRole("textbox", { name: "Test expression" });
  const hints = input.locator(".cm-expression-hint");
  await expect
    .poll(() => page.evaluate(() => window.fixture.hintRequests.length))
    .toBe(1);
  await page.evaluate(() =>
    window.fixture.resolveHints(0, [{ position: 0, label: "old" }])
  );
  await expect(hints).toHaveCount(1);
  await page.getByRole("button", { name: "Change provider" }).click();
  await expect(hints).toHaveCount(0);
  await expect
    .poll(() => page.evaluate(() => window.fixture.hintRequests.length))
    .toBe(2);
  await page.evaluate(() =>
    window.fixture.resolveHints(1, [{ position: 0, label: "new" }])
  );
  await expect(hints.first()).toHaveAttribute("data-label", "new:");
  await page.getByRole("button", { name: "Change value" }).click();
  await expect
    .poll(() => page.evaluate(() => window.fixture.hintRequests.length))
    .toBe(3);
  await page.getByRole("button", { name: "Change provider" }).click();
  expect(
    await page.evaluate(() => window.fixture.hintRequests[2].signal.aborted)
  ).toBe(true);
  await page.evaluate(() =>
    window.fixture.resolveHints(2, [{ position: 0, label: "stale" }])
  );
  await expect(hints).toHaveCount(0);
  await expect
    .poll(() => page.evaluate(() => window.fixture.hintRequests.length))
    .toBe(4);
  await page.evaluate(() =>
    window.fixture.resolveHints(3, [{ position: 0, label: "latest" }])
  );
  await expect(hints.first()).toHaveAttribute("data-label", "latest:");
  await page.getByRole("button", { name: "Toggle enabled" }).click();
  await expect(hints).toHaveCount(0);
  await page.getByRole("button", { name: "Toggle enabled" }).click();
  await expect
    .poll(() => page.evaluate(() => window.fixture.hintRequests.length))
    .toBe(5);
  await page.evaluate(() =>
    window.fixture.resolveHints(4, [{ position: 0, label: "latest" }])
  );
  await expect(hints).toHaveCount(1);
});

test("Escape restores the controlled value without committing", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.fill("discarded");
  await input.press("Escape");
  await expect(input).toHaveText("initial");
  expect(await page.evaluate(() => window.fixture.commits)).toEqual([]);
});

test("discarding a draft clears its retained completion diagnostic", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("f(");
  await expect
    .poll(() =>
      page.evaluate(() =>
        window.fixture.requests.findIndex(
          (request) => request.request.expression === "f("
        )
      )
    )
    .toBeGreaterThanOrEqual(0);
  await page.evaluate(() => {
    const index = window.fixture.requests.findIndex(
      (request) => request.request.expression === "f("
    );
    window.fixture.resolveCompletion(index, {
      items: [],
      signatures: [],
      syntaxDiagnostic: "Expected ')'"
    });
  });
  await expect(page.getByRole("alert")).toHaveText("Expected ')'");
  await expect(input).toHaveAttribute("aria-invalid", "true");
  await input.press("Escape");
  await expect(input).toHaveText("initial");
  await expect(page.getByRole("alert")).toHaveCount(0);
  await expect(input).toHaveAttribute("aria-invalid", "false");
  expect(await page.evaluate(() => window.fixture.commits)).toEqual([]);
});

test("stale analysis is aborted and cannot replace the current preview", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.fill("a");
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(1);
  await input.fill("ab");
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(2);
  expect(
    await page.evaluate(() => window.fixture.analyses[0].signal.aborted)
  ).toBe(true);
  await page.evaluate(() =>
    window.fixture.resolveAnalysis(1, "current preview")
  );
  const preview = page.getByRole("status", { name: "Expression preview" });
  await expect(preview).toContainText("current preview");
  await page.evaluate(() => window.fixture.resolveAnalysis(0, "stale preview"));
  await expect(preview).not.toContainText("stale preview");
});

test("diagnostics and evaluation status remain visible outside completion", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("a😀");
  const preview = page.getByRole("status", { name: "Expression preview" });
  await expect(preview).toHaveAttribute("aria-busy", "true");
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(1);
  await page.evaluate(() =>
    window.fixture.resolveAnalysisResult(0, {
      status: "invalid",
      diagnostic: "Expected expression",
      diagnosticOffset: 3
    })
  );
  await expect(page.getByRole("alert")).toHaveText("Expected expression");
  await expect(preview).toHaveText("Preview unavailable.");
  await expect(input.locator(".cm-expression-diagnostic")).toHaveText("😀");
  await expect(input).toHaveAttribute("aria-invalid", "true");
  const diagnosticId = await input.getAttribute("aria-describedby");
  expect(diagnosticId).toBeTruthy();
  await expect(page.locator(`[id="${diagnosticId}"]`)).toHaveText(
    "Expected expression"
  );

  await input.press("Control+Space");
  await input.press("Escape");
  await expect(page.getByRole("alert")).toHaveText("Expected expression");
  await expect(preview).toHaveText("Preview unavailable.");
  await input.fill("new");
  await expect(input.locator(".cm-expression-diagnostic")).toHaveCount(0);
  await expect(preview).toHaveText("Preview unavailable. (updating...)");
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(2);
  await page.evaluate(() =>
    window.fixture.rejectAnalysis(1, "Service offline")
  );
  await expect(page.getByRole("alert")).toHaveText("Service offline");
  await expect(preview).toHaveText("Preview unavailable.");
});

test("a completion error does not inherit an identical analysis diagnostic range", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("missing");
  await expect
    .poll(() =>
      page.evaluate(() =>
        window.fixture.requests.findIndex(
          (request) => request.request.expression === "missing"
        )
      )
    )
    .toBeGreaterThanOrEqual(0);
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(1);
  await page.evaluate(() =>
    window.fixture.resolveAnalysisResult(0, {
      status: "invalid",
      diagnostic: "Unknown identifier",
      diagnosticOffset: 0,
      diagnosticEndOffset: 7
    })
  );
  await expect(input.locator(".cm-expression-diagnostic")).toHaveText(
    "missing"
  );
  await page.evaluate(() => {
    const index = window.fixture.requests.findIndex(
      (request) => request.request.expression === "missing"
    );
    window.fixture.rejectCompletion(index, "Unknown identifier");
  });
  await expect(page.getByRole("alert")).toHaveText("Unknown identifier");
  await expect(input.locator(".cm-expression-diagnostic")).toHaveCount(0);
});

test("analysis stays visible and its range tracks edits without focus", async ({
  page,
  fixtureUrl
}) => {
  await page.goto(`${fixtureUrl}?value=missing&trackInitial`);
  const input = page.getByRole("textbox", { name: "Test expression" });
  const preview = page.getByRole("status", { name: "Expression preview" });
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(1);
  await page.evaluate(() =>
    window.fixture.resolveAnalysisResult(0, {
      status: "invalid",
      diagnostic: "Unknown identifier",
      diagnosticOffset: 0,
      diagnosticEndOffset: 7
    })
  );
  await expect(input).not.toBeFocused();
  await expect(input.locator(".cm-expression-diagnostic")).toHaveText(
    "missing"
  );
  await expect(input).toHaveAttribute("aria-invalid", "true");
  await input.focus();
  await input.press("Home");
  await page.keyboard.insertText("1 + ");
  await expect(input.locator(".cm-expression-diagnostic")).toHaveText(
    "missing"
  );
  await expect(page.getByRole("alert")).toHaveText("Unknown identifier");
  await expect(preview).toHaveText("Preview unavailable. (updating...)");
  await expect(preview).toHaveAttribute("aria-busy", "true");
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(2);
  await page.evaluate(() => window.fixture.resolveAnalysis(1, "new preview"));
  await expect(input.locator(".cm-expression-diagnostic")).toHaveCount(0);
  await expect(page.getByRole("alert")).toHaveCount(0);
  await expect(preview).toHaveText("new preview");
  await input.press("End");
  await page.keyboard.insertText(" + 1");
  await expect(preview).toHaveText("new preview (updating...)");
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(3);
  await input.blur();
  await expect(input).not.toBeFocused();
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(4);
  await page.evaluate(() =>
    window.fixture.resolveAnalysisResult(3, {
      status: "invalid",
      diagnostic: "Unknown identifier",
      diagnosticOffset: 0,
      diagnosticEndOffset: 7
    })
  );
  await expect(input.locator(".cm-expression-diagnostic")).toHaveText(
    "missing"
  );
  await page.getByRole("button", { name: "Change provider" }).click();
  await expect(input.locator(".cm-expression-diagnostic")).toHaveCount(0);
  await expect(page.getByText("Unknown identifier")).toHaveCount(0);
  await expect(preview).toHaveText("Evaluating...");
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(5);
  await page.evaluate(() => window.fixture.resolveAnalysis(4, "new context"));
  await expect(preview).toHaveText("new context");
  await page.getByRole("button", { name: "Toggle enabled" }).click();
  await expect(preview).toHaveCount(0);
});

test("signature help and completion list use separate surfaces", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.fill("f(");
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(1);
  await page.evaluate(() =>
    window.fixture.resolveCompletion(0, {
      items: [
        {
          label: "width",
          kind: "Variable",
          detail: "Length",
          signatures: ["width: Length"],
          edit: { start: 2, end: 2, text: "width", cursor: 7 }
        }
      ],
      signatures: [{ label: "f(value)", parameters: [{ label: [2, 7] }] }],
      activeParameter: 0
    })
  );
  const signature = page.getByRole("region", {
    name: "Expression signature help"
  });
  const completions = page.locator(".cm-tooltip-autocomplete");
  await expect(signature.locator("strong")).toHaveText("value");
  await expect(signature).toHaveCSS("background-color", "rgb(34, 34, 34)");
  await expect(signature).toHaveCSS("color", "rgb(255, 255, 255)");
  await expect(
    completions.getByRole("option", { name: "width" })
  ).toBeVisible();
  const selected = completions.getByRole("option", { name: "width" });
  await expect(selected).toHaveCSS("background-color", "rgb(85, 85, 85)");
  await input.evaluate((element) => {
    const editor = element.closest(".cm-editor");
    editor.style.setProperty("--expression-popup-background", "#123456");
    editor.style.setProperty("--expression-selection-background", "#345678");
  });
  await expect(signature).toHaveCSS("background-color", "rgb(18, 52, 86)");
  await expect(completions).toHaveCSS("background-color", "rgb(18, 52, 86)");
  await expect(selected).toHaveCSS("background-color", "rgb(52, 86, 120)");
  await expect(selected).toHaveText("width: Length");
  await expect(page.locator(".cm-completionInfo")).toHaveCount(0);
  const [signatureBox, completionBox] = await Promise.all([
    signature.boundingBox(),
    completions.boundingBox()
  ]);
  expect(signatureBox.y + signatureBox.height).toBeLessThanOrEqual(
    completionBox.y
  );
  await page.keyboard.insertText("w");
  await expect(signature.locator("strong")).toHaveText("value");
  await expect(completions).toHaveClass(/cm-tooltip-autocomplete-disabled/);
  await input.press("Escape");
  await expect(signature).toHaveCount(0);
  await expect(completions).toHaveCount(0);
  await expect(
    page.getByRole("status", { name: "Expression preview" })
  ).toBeVisible();
});

test("completion options show signatures and types without a details panel", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("f");
  await expect
    .poll(() =>
      page.evaluate(() =>
        window.fixture.requests.findIndex(
          (request) => request.request.expression === "f"
        )
      )
    )
    .toBeGreaterThanOrEqual(0);
  await page.evaluate(() => {
    const index = window.fixture.requests.findIndex(
      (request) => request.request.expression === "f"
    );
    window.fixture.resolveCompletion(index, {
      items: [
        {
          label: "Find",
          kind: "Method",
          detail: "Pose",
          signatures: [
            "Find(x: Length) -> Pose",
            "Find(x: Length, y: Length) -> Pose"
          ],
          edit: { start: 0, end: 1, text: "Find()", cursor: 5 }
        },
        {
          label: "width",
          kind: "Variable",
          detail: "Length",
          signatures: [],
          edit: { start: 0, end: 1, text: "width", cursor: 5 }
        }
      ],
      signatures: []
    });
  });
  const list = page.getByRole("listbox", { name: "Expression completions" });
  const method = list.getByRole("option", { name: /Find\(x: Length\)/ });
  await expect(method.locator(".cm-completionLabel")).toHaveText(
    "Find(x: Length) -> Pose\nFind(x: Length, y: Length) -> Pose"
  );
  await expect(method).not.toContainText("Method");
  const variable = list.getByRole("option", { name: "width Length" });
  await expect(variable).not.toContainText("Variable");
  await expect(page.locator(".cm-completionInfo")).toHaveCount(0);
  await input.press("ArrowDown");
  await expect(variable).toHaveAttribute("aria-selected", "true");
  await input.press("Enter");
  await expect(input).toHaveText("width");
});

test("focusing an unchanged expression can show signature help without opening completion", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(1);
  await page.evaluate(() =>
    window.fixture.resolveCompletion(0, {
      items: [
        {
          label: "width",
          kind: "Variable",
          detail: "",
          signatures: [],
          edit: { start: 0, end: 0, text: "width", cursor: 5 }
        }
      ],
      signatures: [{ label: "f(value)", parameters: [{ label: [2, 7] }] }],
      activeParameter: 0
    })
  );
  await expect(
    page.getByRole("region", { name: "Expression signature help" })
  ).toHaveText("f(value)");
  await expect(
    page.getByRole("listbox", { name: "Expression completions" })
  ).toHaveCount(0);
});

test("local syntax diagnostics mark the source while evaluation is pending", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("a?");
  await expect
    .poll(() =>
      page.evaluate(() =>
        window.fixture.requests.findIndex(
          (request) => request.request.expression === "a?"
        )
      )
    )
    .toBeGreaterThanOrEqual(0);
  const index = await page.evaluate(() =>
    window.fixture.requests.findIndex(
      (request) => request.request.expression === "a?"
    )
  );
  await page.evaluate(
    (requestIndex) =>
      window.fixture.resolveCompletion(requestIndex, {
        items: [],
        signatures: [],
        syntaxDiagnostic: "Unexpected character",
        syntaxDiagnosticOffset: 1
      }),
    index
  );
  await expect(page.getByRole("alert")).toHaveText("Unexpected character");
  await expect(input.locator(".cm-expression-diagnostic")).toHaveText("?");
  await expect(input).toHaveAttribute("aria-invalid", "true");
});

test("point diagnostics mark the token and unlocated errors do not guess a range", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("1 + unknownName");
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(1);
  await page.evaluate(() =>
    window.fixture.resolveAnalysisResult(0, {
      status: "invalid",
      diagnostic: "Unknown name",
      diagnosticOffset: 4
    })
  );
  await expect(input.locator(".cm-expression-diagnostic")).toHaveText(
    "unknownName"
  );
  await input.press("Control+A");
  await page.keyboard.insertText("1 m + 2 s");
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(2);
  await page.evaluate(() =>
    window.fixture.resolveAnalysisResult(1, {
      status: "invalid",
      diagnostic: "Incompatible dimensions"
    })
  );
  await expect(page.getByRole("alert")).toHaveText("Incompatible dimensions");
  await expect(input.locator(".cm-expression-diagnostic")).toHaveCount(0);
});

test("unterminated strings retain their full range after native analysis", async ({
  page
}) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText('1 + "hello😀');
  await expect
    .poll(() =>
      page.evaluate(() =>
        window.fixture.requests.findIndex(
          (request) => request.request.expression === '1 + "hello😀'
        )
      )
    )
    .toBeGreaterThanOrEqual(0);
  await page.evaluate(() => {
    const index = window.fixture.requests.findIndex(
      (request) => request.request.expression === '1 + "hello😀'
    );
    window.fixture.resolveCompletion(index, {
      items: [],
      signatures: [],
      syntaxDiagnostic: "Unterminated string",
      syntaxDiagnosticOffset: 4,
      syntaxDiagnosticEndOffset: 12,
      syntaxDiagnosticKind: "unterminated-string"
    });
  });
  await expect(input.locator(".cm-expression-diagnostic")).toHaveText(
    '"hello😀'
  );
  await expect
    .poll(() => page.evaluate(() => window.fixture.analyses.length))
    .toBe(1);
  await page.evaluate(() =>
    window.fixture.resolveAnalysisResult(0, {
      status: "invalid",
      diagnostic: "Unclosed string",
      diagnosticKind: "syntax",
      diagnosticOffset: 12
    })
  );
  await expect(page.getByRole("alert")).toHaveText("Unclosed string");
  await expect(input.locator(".cm-expression-diagnostic")).toHaveText(
    '"hello😀'
  );
});

test("argument diagnostics underline the complete incompatible expression", async ({
  page,
  fixtureUrl
}) => {
  await page.routeWebSocket("ws://example.test/expressions", (socket) => {
    socket.onMessage((data) => {
      const request = JSON.parse(String(data));
      if (request.id === undefined) return;
      const result =
        request.method === "initialize"
          ? { capabilities: {} }
          : request.method === "expression/catalog"
            ? testCatalog
            : request.method === "expression/analyze"
              ? {
                  status: "invalid",
                  dependencies: [],
                  diagnostic: {
                    kind: "evaluation",
                    message: "Invalid arguments"
                  }
                }
              : null;
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  await page.evaluate(() => window.serviceFixture.start());
  const input = page.getByRole("textbox", { name: "Standalone expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("Pose(1 m, 2 rad, 0 rad)");
  await expect(page.getByRole("alert")).toContainText("argument 2");
  await expect
    .poll(() =>
      input
        .locator(".cm-expression-diagnostic")
        .evaluateAll((elements) =>
          elements.map((element) => element.textContent).join("")
        )
    )
    .toBe("2 rad");
  await page.evaluate(() => window.serviceFixture.stop());
});

test("native diagnostic ranges convert UTF-8 boundaries to UTF-16", async ({
  page,
  fixtureUrl
}) => {
  await page.routeWebSocket("ws://example.test/expressions", (socket) => {
    socket.onMessage((data) => {
      const request = JSON.parse(String(data));
      if (request.id === undefined) return;
      const result =
        request.method === "initialize"
          ? { capabilities: {} }
          : request.method === "expression/catalog"
            ? testCatalog
            : request.method === "expression/analyze"
              ? {
                  status: "invalid",
                  dependencies: [],
                  diagnostic: {
                    kind: "evaluation",
                    message: "Unknown identifier",
                    offset: 9,
                    endOffset: 16
                  }
                }
              : null;
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  await page.evaluate(() => window.serviceFixture.start());
  const input = page.getByRole("textbox", { name: "Standalone expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText('"😀" + missing');
  await expect(page.getByRole("alert")).toHaveText("Unknown identifier");
  await expect(input.locator(".cm-expression-diagnostic")).toHaveText(
    "missing"
  );
  await page.evaluate(() => window.serviceFixture.stop());
});

test("native UTF-8 diagnostic offsets underline the corresponding UTF-16 character", async ({
  page,
  fixtureUrl
}) => {
  await page.routeWebSocket("ws://example.test/expressions", (socket) => {
    socket.onMessage((data) => {
      const request = JSON.parse(String(data));
      if (request.id === undefined) return;
      const result =
        request.method === "initialize"
          ? { capabilities: {} }
          : request.method === "expression/catalog"
            ? testCatalog
            : request.method === "expression/analyze"
              ? {
                  status: "invalid",
                  dependencies: [],
                  diagnostic: {
                    kind: "syntax",
                    message: "Native syntax error",
                    offset: 4
                  }
                }
              : null;
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  await page.evaluate(() => window.serviceFixture.start());
  const input = page.getByRole("textbox", { name: "Standalone expression" });
  await input.fill("😀?");
  await expect(page.getByRole("alert")).toHaveText("Native syntax error");
  await expect(input.locator(".cm-expression-diagnostic")).toHaveText("?");
  await page.evaluate(() => window.serviceFixture.stop());
});

test("completion cursor is measured in UTF-16 code units", async ({ page }) => {
  const input = page.getByRole("textbox", { name: "Test expression" });
  const expression = "😀a";
  await input.fill(expression);
  await expect
    .poll(() => page.evaluate(() => window.fixture.requests.length))
    .toBe(1);
  expect(
    await page.evaluate(() => window.fixture.requests[0].request.cursor)
  ).toBe(expression.length);
});

test("reusable service client supplies completion and analysis to the editor", async ({
  page,
  fixtureUrl
}) => {
  const methods = [];
  await page.routeWebSocket("ws://example.test/expressions", (socket) => {
    socket.onMessage((data) => {
      const request = JSON.parse(String(data));
      methods.push(request.method);
      if (request.id === undefined) {
        return;
      }
      let result = null;
      if (request.method === "initialize") {
        result = { capabilities: {} };
      } else if (request.method === "expression/analyze") {
        result = {
          status: "valid",
          dependencies: [],
          preview: { type: "Quantity", value: 2 }
        };
      } else if (request.method === "expression/catalog") {
        result = testCatalog;
      }
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html") +
      "?expectedType=Pose"
  );
  await page.evaluate(() => window.serviceFixture.start());
  const input = page.getByRole("textbox", { name: "Standalone expression" });
  await input.fill("w");
  await expect(page.getByRole("option", { name: "width" })).toBeVisible();
  await expect(
    page.getByRole("status", { name: "Expression preview" })
  ).toContainText("Preview (Quantity): 2");
  await expect(page.getByRole("alert")).toContainText(
    "Expected Pose, but this expression produces Quantity."
  );
  expect(methods).toContain("expression/setVariables");
  expect(methods).toContain("expression/catalog");
  expect(methods).not.toContain("textDocument/completion");
  expect(methods).not.toContain("textDocument/signatureHelp");
  expect(methods).toContain("expression/analyze");
  await page.evaluate(() => window.serviceFixture.stop());
});

test("service snippets select and navigate editable constructor arguments", async ({
  page,
  fixtureUrl
}) => {
  await page.routeWebSocket("ws://example.test/expressions", (socket) => {
    socket.onMessage((data) => {
      const request = JSON.parse(String(data));
      if (request.id === undefined) {
        return;
      }
      let result = null;
      if (request.method === "initialize") {
        result = { capabilities: {} };
      } else if (request.method === "expression/catalog") {
        result = testCatalog;
      }
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  await page.evaluate(() => window.serviceFixture.start());
  const input = page.getByRole("textbox", { name: "Standalone expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("call(Pos)");
  await input.press("ArrowLeft");
  await expect(
    page.getByRole("option", {
      name: "Pose(x: Length, y: Length, heading: Angle)"
    })
  ).toBeVisible();
  await input.press("Enter");
  await expect(input).toHaveText("call(Pose(0 m, 0 m, 0 rad))");

  const selectedText = () =>
    input.evaluate(() => document.getSelection().toString());
  await expect.poll(selectedText).toBe("0 m");
  await input.pressSequentially("123 meters");
  await input.press("Tab");
  await expect.poll(selectedText).toBe("0 m");
  await input.pressSequentially("2 meters");
  await input.press("Tab");
  await expect.poll(selectedText).toBe("0 rad");
  await input.pressSequentially("1.5 rad");
  await input.press("Tab");
  const expected = "call(Pose(123 meters, 2 meters, 1.5 rad))";
  await expect(input).toHaveText(expected);
  await expect
    .poll(() => selectionRange(input))
    .toEqual([expected.length - 1, expected.length - 1]);
  await page.evaluate(() => window.serviceFixture.stop());
});

test("the input lets users select a specific constructor overload", async ({
  page,
  fixtureUrl
}) => {
  await page.routeWebSocket("ws://example.test/expressions", (socket) => {
    socket.onMessage((data) => {
      const request = JSON.parse(String(data));
      if (request.id === undefined) {
        return;
      }
      let result = null;
      if (request.method === "initialize") {
        result = { capabilities: {} };
      } else if (request.method === "expression/catalog") {
        result = testCatalog;
      }
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  await page.evaluate(() => window.serviceFixture.start());
  const input = page.getByRole("textbox", { name: "Standalone expression" });
  await input.fill("Po");
  await expect(
    page.getByRole("option", {
      name: "Pose(x: Length, y: Length, heading: Angle)"
    })
  ).toBeVisible();
  await page
    .getByRole("option", {
      name: "Pose(translation: Translation, rotation: Rotation)"
    })
    .click();
  await expect(input).toHaveText(
    "Pose(Translation(0 m, 0 m), Rotation(0 rad))"
  );
  await page.evaluate(() => window.serviceFixture.stop());
});

test("local highlighting and unambiguous parameter hints update while editing", async ({
  page,
  fixtureUrl
}) => {
  await page.routeWebSocket("ws://example.test/expressions", (socket) => {
    socket.onMessage((data) => {
      const request = JSON.parse(String(data));
      if (request.id === undefined) return;
      const result =
        request.method === "initialize"
          ? { capabilities: {} }
          : request.method === "expression/catalog"
            ? testCatalog
            : null;
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  await page.evaluate(() => window.serviceFixture.start());
  const input = page.getByRole("textbox", { name: "Standalone expression" });
  await input.focus();
  await input.press("Control+A");
  await page.keyboard.insertText("Pose(1 m, 2 m, 0 rad)");
  await expect(input.locator(".cm-expression-function")).toHaveText("Pose");
  await expect(input.locator(".cm-expression-number")).toHaveCount(3);
  await expect(input.locator(".cm-expression-hint")).toHaveCount(3);
  await expect(input.locator(".cm-expression-hint").first()).toHaveAttribute(
    "data-label",
    "x:"
  );
  await page.evaluate(() => window.serviceFixture.stop());
});

test("catalog is cached and refreshed when declarations change", async ({
  page,
  fixtureUrl
}) => {
  let requests = 0;
  let declared = false;
  await page.routeWebSocket("ws://example.test/expressions", (socket) => {
    socket.onMessage((data) => {
      const request = JSON.parse(String(data));
      if (request.id === undefined) return;
      if (request.method === "expression/setDeclarations") declared = true;
      let result = null;
      if (request.method === "initialize") result = { capabilities: {} };
      if (request.method === "expression/catalog") {
        requests += 1;
        result = {
          ...testCatalog,
          variables: declared
            ? { robot: { name: "Pose" } }
            : testCatalog.variables
        };
      }
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  await page.evaluate(() => window.serviceFixture.start());
  const first = await page.evaluate(() => window.serviceFixture.catalog());
  await page.evaluate(() => window.serviceFixture.catalog());
  expect(first.variables).toHaveProperty("width");
  expect(requests).toBe(1);
  await page.evaluate(() => window.serviceFixture.configureDeclarations());
  const next = await page.evaluate(() => window.serviceFixture.catalog());
  expect(next.variables).toHaveProperty("robot");
  expect(next.variables).not.toHaveProperty("width");
  expect(requests).toBe(2);
  await page.evaluate(() => window.serviceFixture.stop());
});

test("service client restores variables and declarations after reconnecting", async ({
  page,
  fixtureUrl
}) => {
  const connections = [];
  await page.routeWebSocket("ws://example.test/expressions", (socket) => {
    const methods = [];
    connections.push({ socket, methods });
    socket.onMessage((data) => {
      const request = JSON.parse(String(data));
      methods.push(request.method);
      if (request.id === undefined) {
        return;
      }
      let result = null;
      if (request.method === "initialize") {
        result = { capabilities: {} };
      } else if (request.method === "expression/analyze") {
        result = {
          status: "valid",
          dependencies: [],
          preview: { type: "Quantity", value: 2 }
        };
      }
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  await page.evaluate(() => window.serviceFixture.start());
  await page.evaluate(() => window.serviceFixture.configureDeclarations());
  connections[0].socket.close();
  await expect
    .poll(() => page.evaluate(() => window.serviceFixture.isDisconnected()))
    .toBe(true);
  const result = await page.evaluate(() => window.serviceFixture.analyze());
  expect(result.preview.value).toBe(2);
  expect(
    connections[1].methods.filter((method) => method !== "expression/catalog")
  ).toEqual([
    "initialize",
    "initialized",
    "expression/setVariables",
    "expression/setDeclarations",
    "expression/analyze"
  ]);
  await page.evaluate(() => window.serviceFixture.stop());
});

test("dimension comparison treats omitted exponents as zero", async ({
  page,
  fixtureUrl
}) => {
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  expect(
    await page.evaluate(() =>
      window.serviceFixture.dimensionsEqual(
        { meter: 1, second: 0 },
        { meter: 1 }
      )
    )
  ).toBe(true);
});

test("dimension comparison detects different exponents", async ({
  page,
  fixtureUrl
}) => {
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  expect(
    await page.evaluate(() =>
      window.serviceFixture.dimensionsEqual({ meter: 1 }, { second: 1 })
    )
  ).toBe(false);
});

test("dimension comparison rejects unknown base-unit names", async ({
  page,
  fixtureUrl
}) => {
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  await expect(
    page.evaluate(() =>
      window.serviceFixture.dimensionsEqual(
        { meter: 1 },
        { second: 1, meters: 1 }
      )
    )
  ).rejects.toThrow("Unknown dimension base unit: meters");
});

test("indexed geometry IDs reject negative and fractional indices", async ({
  page,
  fixtureUrl
}) => {
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  expect(
    await page.evaluate(() =>
      window.serviceFixture.parseGeometryComponentId("vertex.2.x")
    )
  ).toBe("vertex.2.x");
  for (const id of ["vertex.-1.x", "corner.1.5.y"]) {
    await expect(
      page.evaluate(
        (value) => window.serviceFixture.parseGeometryComponentId(value),
        id
      )
    ).rejects.toThrow("Invalid geometry component identifier");
  }
});

for (const representation of [
  "regular-polygon-inscribed-circle",
  "regular-polygon-circumscribed-circle"
]) {
  test(`geometry analysis accepts ${representation} as Polygon`, async ({
    page,
    fixtureUrl
  }) => {
    await page.routeWebSocket("ws://example.test/expressions", (socket) => {
      socket.onMessage((data) => {
        const request = JSON.parse(String(data));
        if (request.id === undefined) {
          return;
        }
        const result =
          request.method === "initialize"
            ? { capabilities: {} }
            : request.method === "expression/analyzeGeometryHandles"
              ? {
                  handleId: "regular",
                  type: "Polygon",
                  representation,
                  canInsertVertex: false,
                  components: [
                    "center.x",
                    "center.y",
                    "center.heading",
                    "radius",
                    "vertexCount"
                  ].map((id) => ({
                    id,
                    value: id === "vertexCount" ? 6 : 1,
                    editable: true,
                    reason: ""
                  }))
                }
              : null;
        socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
      });
    });
    await page.goto(
      fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
    );
    await page.evaluate(() => window.serviceFixture.start());
    const geometry = await page.evaluate(() =>
      window.serviceFixture.analyzeGeometry()
    );
    expect(geometry.type).toBe("Polygon");
    expect(geometry.representation).toBe(representation);
    expect(geometry.components.map((component) => component.id)).toEqual([
      "center.x",
      "center.y",
      "center.heading",
      "radius",
      "vertexCount"
    ]);
    await page.evaluate(() => window.serviceFixture.stop());
  });
}

test("geometry analysis rejects extra rectangle corners", async ({
  page,
  fixtureUrl
}) => {
  await page.routeWebSocket("ws://example.test/expressions", (socket) => {
    socket.onMessage((data) => {
      const request = JSON.parse(String(data));
      if (request.id === undefined) {
        return;
      }
      let result = null;
      if (request.method === "initialize") {
        result = { capabilities: {} };
      } else if (request.method === "expression/analyzeGeometryHandles") {
        const ids = [
          "center.x",
          "center.y",
          "center.heading",
          "size.x",
          "size.y",
          "corner.0.x",
          "corner.0.y",
          "corner.0.heading",
          "corner.1.x",
          "corner.1.y",
          "corner.2.x"
        ];
        result = {
          handleId: "1",
          type: "Rectangle",
          representation: "rectangle-corners",
          canInsertVertex: false,
          components: ids.map((id) => ({
            id,
            value: 1,
            editable: true,
            reason: ""
          }))
        };
      }
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  await page.evaluate(() => window.serviceFixture.start());
  await expect(
    page.evaluate(() => window.serviceFixture.analyzeGeometry())
  ).rejects.toThrow("Invalid geometry component layout");
  await page.evaluate(() => window.serviceFixture.stop());
});

for (const [label, dimension, expectedError] of [
  [
    "accepts supported base-unit names",
    {
      meter: 1,
      kilogram: 0,
      second: -2,
      ampere: 0,
      kelvin: 0,
      mole: 0,
      candela: 0,
      currency: 0,
      count: 0,
      radian: 0
    },
    null
  ],
  [
    "rejects an unknown base-unit name",
    { meters: 1 },
    "Invalid expression analysis dimension"
  ]
]) {
  test(`analysis ${label}`, async ({ page, fixtureUrl }) => {
    await page.routeWebSocket("ws://example.test/expressions", (socket) => {
      socket.onMessage((data) => {
        const request = JSON.parse(String(data));
        if (request.id === undefined) {
          return;
        }
        let result = null;
        if (request.method === "initialize") {
          result = { capabilities: {} };
        } else if (request.method === "expression/analyze") {
          result = {
            status: "valid",
            dependencies: [],
            preview: { type: "Quantity", value: 2, dimension }
          };
        }
        socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
      });
    });
    await page.goto(
      fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
    );
    await page.evaluate(() => window.serviceFixture.start());
    const result = await page.evaluate(async () => {
      try {
        return { analysis: await window.serviceFixture.analyze() };
      } catch (error) {
        return { error: error.message };
      }
    });
    if (expectedError) {
      expect(result.error).toBe(expectedError);
    } else {
      expect(result.analysis.preview.dimension).toEqual(dimension);
    }
    await page.evaluate(() => window.serviceFixture.stop());
  });
}

test("expression provider reports a dimension mismatch", async ({
  page,
  fixtureUrl
}) => {
  await page.routeWebSocket("ws://example.test/expressions", (socket) => {
    socket.onMessage((data) => {
      const request = JSON.parse(String(data));
      if (request.id === undefined) {
        return;
      }
      let result = null;
      if (request.method === "initialize") {
        result = { capabilities: {} };
      } else if (request.method === "expression/analyze") {
        result = {
          status: "valid",
          dependencies: [],
          preview: { type: "Quantity", value: 2, dimension: { meter: 1 } }
        };
      } else if (request.method === "expression/catalog") {
        result = testCatalog;
      }
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  const url = new URL(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  url.searchParams.set("expectedDimension", JSON.stringify({ second: 1 }));
  await page.goto(url.toString());
  await page.evaluate(() => window.serviceFixture.start());
  await page
    .getByRole("textbox", { name: "Standalone expression" })
    .fill("2 m");
  await expect(page.getByRole("alert")).toHaveText(
    "Expected second, but this expression produces meter."
  );
  await page.evaluate(() => window.serviceFixture.stop());
});

test("native catalog constructor completions have valid distinct defaults", async ({
  page,
  fixtureUrl
}) => {
  const executable = process.env.EXPRESSION_SERVICE_BIN;
  test.skip(
    !executable,
    "Set EXPRESSION_SERVICE_BIN to the standalone native server"
  );
  const errors = [];
  const server = await startExpressionWebSocketServer({
    executable,
    allowedOrigins: [new URL(fixtureUrl).origin],
    onError: (error) => errors.push(error.message)
  });
  try {
    const url = new URL(
      fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
    );
    url.searchParams.set("ws", server.url);
    await page.goto(url.toString());
    await page.evaluate(() => window.serviceFixture.start());
    for (const [name, count, preferred, type] of [
      ["Pose", 9, "Pose(x, y, heading)", "Pose"],
      ["Translation", 4, "Translation(x, y)", "Translation"],
      ["Rotation", 3, "Rotation(angle)", "Rotation"],
      ["Transform", 10, "Transform(x, y, heading)", "Transform"],
      ["Rectangle", 4, "Rectangle(x, y, width, height)", "Rectangle"],
      ["Ellipse", 6, "Ellipse(x, y, xSemiAxis, ySemiAxis)", "Ellipse"],
      [
        "Inscribed",
        2,
        "Inscribed(x, y, heading, radius, vertexCount)",
        "Polygon"
      ],
      [
        "Circumscribed",
        2,
        "Circumscribed(x, y, heading, radius, vertexCount)",
        "Polygon"
      ]
    ]) {
      const items = await page.evaluate(
        (name) => window.serviceFixture.constructorCompletions(name),
        name
      );
      expect(items, name).toHaveLength(count);
      expect(items[0].label).toBe(preferred);
      expect(new Set(items.map((item) => item.label)).size).toBe(count);
      for (const item of items) {
        expect(item.analysis.status, item.edit.text).toBe("valid");
        expect(item.analysis.preview.type, item.edit.text).toBe(type);
        for (const stop of item.edit.tabstops ?? []) {
          expect(
            item.edit.text.slice(stop.start, stop.end),
            item.label
          ).not.toBe("");
        }
      }
    }
    await page.evaluate(() => window.serviceFixture.stop());
  } finally {
    await server.close();
  }
  expect(errors).toEqual([]);
});

for (const overload of [
  {
    name: "rotation components",
    prefix: "Rot",
    label: /^Rotation\(cos: [^,]+, sin: [^)]+\) -> Rotation$/,
    text: "Rotation(1, 0)",
    firstArgument: "1",
    secondArgument: "0"
  },
  {
    name: "dimensioned circle",
    prefix: "Ell",
    label: /^Ellipse\(center: Translation, radius: Length\) -> Ellipse$/,
    text: "Ellipse(Translation(0 m, 0 m), 1 m)",
    firstArgument: "Translation(0 m, 0 m)",
    secondArgument: "1 m"
  }
]) {
  test(`native ${overload.name} overload inserts its own navigable snippet`, async ({
    page,
    fixtureUrl
  }) => {
    const executable = process.env.EXPRESSION_SERVICE_BIN;
    test.skip(
      !executable,
      "Set EXPRESSION_SERVICE_BIN to the standalone native server"
    );
    const errors = [];
    const server = await startExpressionWebSocketServer({
      executable,
      allowedOrigins: [new URL(fixtureUrl).origin],
      onError: (error) => errors.push(error.message)
    });
    try {
      const url = new URL(
        fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
      );
      url.searchParams.set("ws", server.url);
      await page.goto(url.toString());
      await page.evaluate(() => window.serviceFixture.start());
      const input = page.getByRole("textbox", {
        name: "Standalone expression"
      });
      await input.fill(overload.prefix);
      await page
        .getByRole("option", { name: overload.label, exact: true })
        .click();
      await expect(input).toHaveText(overload.text);
      await expect
        .poll(() => input.evaluate(() => document.getSelection().toString()))
        .toBe(overload.firstArgument);
      await input.press("Tab");
      await expect
        .poll(() => input.evaluate(() => document.getSelection().toString()))
        .toBe(overload.secondArgument);
      await input.press("Tab");
      await expect(input).toBeFocused();
      await expect
        .poll(() => selectionRange(input))
        .toEqual([overload.text.length, overload.text.length]);
      await page.evaluate(() => window.serviceFixture.stop());
    } finally {
      await server.close();
    }
    expect(errors).toEqual([]);
  });
}

test("standalone service provides geometry completion and evaluation to the editor", async ({
  page,
  fixtureUrl
}) => {
  const executable = process.env.EXPRESSION_SERVICE_BIN;
  test.skip(
    !executable,
    "Set EXPRESSION_SERVICE_BIN to the standalone native server"
  );
  const errors = [];
  const server = await startExpressionWebSocketServer({
    executable,
    allowedOrigins: [new URL(fixtureUrl).origin],
    onError: (error) => errors.push(error.message)
  });
  try {
    const url = new URL(
      fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
    );
    url.searchParams.set("ws", server.url);
    await page.goto(url.toString());
    await page.evaluate(() => window.serviceFixture.start());
    const input = page.getByRole("textbox", { name: "Standalone expression" });
    await input.fill("Pos");
    const geometry = page.getByRole("option", {
      name: "Pose(x: Length, y: Length, heading: Angle)"
    });
    await expect(geometry).toBeVisible();
    await input.fill("wid");
    await page.getByRole("option", { name: "width" }).click();
    await expect(
      page.getByRole("status", { name: "Expression preview" })
    ).toContainText("Preview (Quantity, meter): 2");
    await page.evaluate(() => window.serviceFixture.stop());
  } finally {
    await server.close();
  }
  expect(errors).toEqual([]);
});
