import { expect, test } from "@playwright/test";
import { createServer, type ViteDevServer } from "vite";

let server: ViteDevServer;
let origin: string;

test.beforeAll(async () => {
  server = await createServer({
    logLevel: "error",
    server: {
      host: "127.0.0.1",
      port: 0,
      strictPort: false,
      watch: { ignored: ["**"] }
    },
    optimizeDeps: { entries: ["tests/deletePathFixture.ts"] }
  });
  await server.listen();
  const address = server.httpServer?.address();
  if (!address || typeof address === "string") {
    throw new Error("Vite did not provide a TCP address");
  }
  origin = `http://127.0.0.1:${address.port}`;
});

test.afterAll(async () => {
  await server?.close();
});

test("the active workspace opens the CLI-requested project", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  await page.evaluate(async () => {
    const fixture = "/tests/workspaceFixture.tsx";
    await (await import(fixture)).mountWorkspace(true, undefined, "", true);
  });
  await expect(page.locator('input[value="RequestedPath"]')).toBeVisible({
    timeout: 20000
  });
  expect(
    await page.evaluate(
      async (file) => (await import(file)).requestedProjectCount(),
      "/tests/workspaceFixture.tsx"
    )
  ).toBe(1);
});

test("renames a saved path with a case-only filename change", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    await (await import(file)).mountWorkspace(true, undefined, "", true);
  }, fixture);
  const name = page.locator('input[value="RequestedPath"]');
  await name.dblclick();
  await name.fill("requested");
  await page.keyboard.press("Enter");
  await expect(page.locator('input[value="requested"]')).toBeVisible();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectoryNames(),
        fixture
      )
    )
    .toEqual(["requested.traj"]);
});

test("warns when configured code generation is unavailable", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    await (await import(file)).mountWorkspace(true, "C++", "", true);
  }, fixture);
  await expect(page.locator('input[value="RequestedPath"]')).toBeVisible({
    timeout: 20000
  });
  await expect(page.getByRole("alert")).toContainText(
    "C++ code generation is not supported."
  );
});

test("generates Java from saved inputs and pauses after a save failure", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    await (await import(file)).mountWorkspace(true, "Java", "", true);
  }, fixture);
  await expect(page.locator('input[value="RequestedPath"]')).toBeVisible({
    timeout: 20000
  });
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file)).generatedJavaFile("ChoreoVars.java"),
        fixture
      )
    )
    .toContain("package frc.robot;");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file)).generatedJavaFile("ChoreoTraj.java"),
        fixture
      )
    )
    .toContain("public record ChoreoTraj");
  const count = await page.evaluate(
    async (file) => (await import(file)).generatedJavaWriteCount(),
    fixture
  );
  await page.evaluate(
    async (file) => (await import(file)).setProjectWritesFail(true),
    fixture
  );
  const name = page.locator('input[value="RequestedPath"]');
  await name.dblclick();
  await name.fill("Changed");
  await page.keyboard.press("Enter");
  const retry = page.getByRole("button", {
    name: "Error while Saving. Click to retry."
  });
  await expect(retry).toBeEnabled();
  expect(
    await page.evaluate(
      async (file) => (await import(file)).generatedJavaWriteCount(),
      fixture
    )
  ).toBe(count);
  await page.evaluate(
    async (file) => (await import(file)).setProjectWritesFail(false),
    fixture
  );
  await retry.click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).generatedJavaWriteCount(),
        fixture
      )
    )
    .toBeGreaterThan(count);
});

test("serializes in-flight codegen writes with later project saves", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    const workspace = await import(file);
    workspace.holdJavaWrites();
    await workspace.mountWorkspace(true, "Java", "", true);
  }, fixture);
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).pendingJavaWriteCount(),
        fixture
      )
    )
    .toBe(1);
  const name = page.locator('input[value="RequestedPath"]');
  await name.dblclick();
  await name.fill("Changed");
  await page.keyboard.press("Enter");
  await page.waitForTimeout(500);
  expect(
    await page.evaluate(
      async (file) => (await import(file)).savedTrajectoryNames(),
      fixture
    )
  ).toEqual(["Requested.traj"]);
  expect(
    await page.evaluate(
      async (file) => (await import(file)).pendingJavaWriteCount(),
      fixture
    )
  ).toBe(1);
  await page.evaluate(
    async (file) => (await import(file)).releaseJavaWrites(),
    fixture
  );
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectoryNames(),
        fixture
      )
    )
    .toEqual(["Changed.traj"]);
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).generatedJavaWriteCount(),
        fixture
      )
    )
    .toBeGreaterThan(1);
});

test("keeps variable output stale when evaluation fails but updates trajectory metadata", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    await (
      await import(file)
    ).mountWorkspace(true, "Java", "number: Number = 1;", true);
  }, fixture);
  await expect(page.getByRole("alert")).toContainText(
    "Java variables were not updated"
  );
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file)).generatedJavaFile("ChoreoTraj.java"),
        fixture
      )
    )
    .toContain("public record ChoreoTraj");
  expect(
    await page.evaluate(
      async (file) => (await import(file)).generatedJavaFile("ChoreoVars.java"),
      fixture
    )
  ).toBeNull();
});

test("enables Java code generation from project settings", async ({ page }) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    await (await import(file)).mountWorkspace(false, undefined, "", true);
  }, fixture);
  await expect(page.locator('input[value="NewPath"]')).toBeVisible();
  await page.getByRole("button", { name: "Main Menu" }).click();
  await page.getByText("Document Settings", { exact: true }).click();
  await page.getByRole("tab", { name: "Code Generation" }).click();
  await page
    .getByRole("button", { name: "Choose Folder for Generated Files" })
    .click();
  await page
    .getByRole("checkbox", { name: "Generate Variables File" })
    .uncheck();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file)).generatedJavaFile("ChoreoTraj.java"),
        fixture
      )
    )
    .toContain("package frc.robot;");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file)).generatedJavaFile("ChoreoVars.java"),
        fixture
      )
    )
    .toBeNull();
});

test("variables open on the right with shared expression styling and saved edits", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    await (await import(file)).mountWorkspace(false, undefined, "", true);
  }, fixture);
  await expect(page.locator('input[value="NewPath"]')).toBeVisible();
  const tab = page.getByRole("button", { name: "Variables", exact: true });
  const panel = page.getByRole("complementary", { name: "Variables document" });
  await expect(panel).toHaveCount(0);
  await expect(tab).toHaveAttribute("aria-expanded", "false");
  await expect(tab.locator("svg")).toHaveAttribute("viewBox", "50 100 300 300");
  await expect(
    page.getByRole("button", { name: "Path Gradients" })
  ).toBeVisible();
  await expect(page.getByRole("button", { name: "View Layers" })).toBeVisible();
  await page.getByRole("button", { name: "Main Menu" }).click();
  await page.getByText("Document Settings", { exact: true }).click();
  await expect(
    page.getByRole("textbox", { name: "Variables and robot configuration" })
  ).toHaveCount(0);
  await expect(
    page.getByRole("region", { name: "Robot configuration summary" })
  ).toBeVisible();
  await page.getByRole("tab", { name: "Controls" }).click();
  await expect(page.getByText("FIELD VIEW", { exact: true })).toBeVisible();
  await expect(
    page.getByRole("region", { name: "Robot configuration summary" })
  ).toHaveCount(0);
  await page.getByRole("tab", { name: "Robot Config" }).click();
  await page
    .locator(".MuiModal-root button")
    .filter({ has: page.getByTestId("CloseIcon") })
    .click();
  await page.getByRole("button", { name: "Main Menu" }).click();
  const field = page.locator('svg[aria-label="Field"]');
  await field.click({ position: { x: 200, y: 200 } });
  const pose = page.getByRole("textbox", { name: "Waypoint 1 pose" });
  await expect(pose).toHaveCSS("color", "rgb(230, 237, 243)");
  expect(
    await pose.evaluate((node) => getComputedStyle(node).fontFamily)
  ).toContain("Roboto Mono Variable");
  await expect(pose.locator(".cm-expression-function")).toHaveText("Pose");
  await tab.click();
  await expect(tab).toHaveAttribute("aria-expanded", "true");
  await expect(tab.locator('[data-testid="CloseIcon"]')).toBeVisible();
  await expect(panel).toBeVisible();
  const editor = page.getByRole("textbox", {
    name: "Variables and robot configuration"
  });
  await expect(editor).toHaveCSS("color", "rgb(230, 237, 243)");
  expect(
    await editor.evaluate((node) => getComputedStyle(node).fontFamily)
  ).toContain("Roboto Mono Variable");
  await expect(editor.locator(".cm-expression-keyword").first()).toHaveText(
    "namespace"
  );
  await expect(editor.locator(".cm-expression-type").first()).toHaveText(
    "Mass"
  );
  await expect(editor.locator(".cm-expression-number").first()).toHaveText(
    "150"
  );
  await expect(editor.locator(".cm-expression-function").first()).toHaveText(
    "Polygon"
  );
  for (const property of [
    "font-family",
    "font-size",
    "line-height",
    "color",
    "caret-color"
  ]) {
    const value = await editor.evaluate(
      (node, name) => getComputedStyle(node).getPropertyValue(name),
      property
    );
    await expect(pose).toHaveCSS(property, value);
  }
  for (const token of ["function", "number"]) {
    const color = await editor
      .locator(`.cm-expression-${token}`)
      .first()
      .evaluate((node) => getComputedStyle(node).color);
    await expect(pose.locator(`.cm-expression-${token}`).first()).toHaveCSS(
      "color",
      color
    );
  }
  await expect(editor.locator(".cm-expression-comment").first()).toContainText(
    "transitional generator"
  );
  const source =
    "value: Number = 3;\n// note\npose: Pose = Pose(1 m, 2 m, 0 rad);";
  await editor.fill(source);
  await expect(editor.locator(".cm-expression-comment")).toHaveText("// note");
  await expect(editor.locator(".cm-expression-number")).toHaveCount(4);
  await tab.click();
  await tab.click();
  await expect(
    page.getByRole("textbox", { name: "Variables and robot configuration" })
  ).toHaveText(source, { useInnerText: true });
  await page.getByRole("button", { name: "Save Project", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedVariables(),
        fixture
      )
    )
    .toBe(source);
});

test("variables editor reports a missing robot configuration declaration", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    const workspace = await import(file);
    workspace.checkConfigMass();
    await workspace.mountWorkspace(false, undefined, "", true);
  }, fixture);
  await expect(page.locator('input[value="NewPath"]')).toBeVisible();
  await page.getByRole("button", { name: "Main Menu" }).click();
  await page.getByText("Document Settings", { exact: true }).click();
  await expect(
    page.getByRole("region", { name: "Robot configuration summary" })
  ).toContainText("Mass: 50 kg");
  await page
    .locator(".MuiModal-root button")
    .filter({ has: page.getByTestId("CloseIcon") })
    .click();
  await page.getByRole("button", { name: "Main Menu" }).click();
  await page.getByRole("button", { name: "Variables", exact: true }).click();
  const panel = page.getByRole("complementary", { name: "Variables document" });
  const editor = panel.getByRole("textbox", {
    name: "Variables and robot configuration"
  });
  const source = await editor.innerText();
  expect(source).toContain("mass: Mass = 150 lb;");
  await editor.fill(source.replace("mass: Mass", "// mass: Mass"));
  const error = panel.getByRole("alert");
  await expect(error).toContainText(
    "Robot configuration: missing or invalid declaration: config.mass"
  );
  await expect(error).toContainText("previous valid robot configuration");
  await expect(error).toBeInViewport();
  await editor.fill(source);
  await expect(error).toHaveCount(0);
});

test("generates all paths and skips fresh output in an outdated batch", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    await (await import(file)).mountWorkspace(false, undefined, "", true);
  }, fixture);
  const field = page.locator('svg[aria-label="Field"]');
  await expect(field).toBeVisible({ timeout: 20000 });
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Field has no bounds");
  await field.click({
    position: { x: bounds.width * 0.4, y: bounds.height * 0.4 }
  });
  await field.click({
    position: { x: bounds.width * 0.6, y: bounds.height * 0.6 }
  });
  await page.getByRole("button", { name: "Duplicate Path" }).click();
  await page.getByRole("button", { name: "Generate All", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).generatedTrajectoryNames(),
        fixture
      )
    )
    .toHaveLength(2);
  await expect(
    page.getByRole("button", { name: "Generate All", exact: true })
  ).toBeVisible();
  await page.getByRole("button", { name: "Generate All Outdated" }).click();
  await expect(
    page.getByRole("button", { name: "Generate All", exact: true })
  ).toBeVisible();
  expect(
    await page.evaluate(
      async (file) => (await import(file)).generatedTrajectoryNames(),
      fixture
    )
  ).toHaveLength(2);
  await page.getByRole("button", { name: /Pose Waypoint 1/ }).click();
  const pose = page.getByRole("textbox", { name: "Waypoint 1 pose" });
  await pose.fill("Pose(2 m, 3 m, 0 rad)");
  await pose.press("Enter");
  await expect
    .poll(() =>
      page.evaluate(
        async () =>
          (await import("/src/document/DocumentManager.ts")).doc.pathlist
            .activePath.params.waypoints[0].pose.serialize.val?.translation
      )
    )
    .toEqual({ x: 2, y: 3 });
  await page.getByRole("button", { name: "Generate All Outdated" }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).generatedTrajectoryNames(),
        fixture
      )
    )
    .toHaveLength(3);
  await expect(
    page.getByRole("button", { name: "Generate All", exact: true })
  ).toBeVisible();
  expect(
    await page.evaluate(
      async (file) => (await import(file)).generatedTrajectoryNames(),
      fixture
    )
  ).toHaveLength(3);
});

test("cancelling a batch leaves an independent generation running", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    const module = await import(file);
    module.holdGenerators();
    await module.mountWorkspace(false, undefined, "", true);
  }, fixture);
  const field = page.locator('svg[aria-label="Field"]');
  await expect(field).toBeVisible({ timeout: 20000 });
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Field has no bounds");
  await field.click({
    position: { x: bounds.width * 0.4, y: bounds.height * 0.4 }
  });
  await field.click({
    position: { x: bounds.width * 0.6, y: bounds.height * 0.6 }
  });
  for (let i = 0; i < 3; i++) {
    await page.getByRole("button", { name: "Duplicate Path" }).click();
  }
  await page
    .getByRole("button", { name: "Generate Path", exact: true })
    .click();
  await expect(
    page.getByRole("button", { name: "Cancel Generation" })
  ).toBeEnabled();
  await page.getByRole("button", { name: "Generate All", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).generatedTrajectoryNames(),
        fixture
      )
    )
    .toHaveLength(3);
  await page.getByRole("button", { name: "Cancel Batch" }).click();
  await expect
    .poll(() =>
      page.evaluate(async (file) => (await import(file)).cancelCount(), fixture)
    )
    .toBe(2);
  await expect(
    page.getByRole("button", { name: "Generate All", exact: true })
  ).toBeVisible();
  await expect(
    page.getByRole("button", { name: "Cancel Generation" })
  ).toBeEnabled();
  await page.evaluate(
    async (file) => (await import(file)).finishGenerators(),
    fixture
  );
  await expect(
    page.getByRole("button", { name: "Generate Path", exact: true })
  ).toBeEnabled();
});

test("first press selects and drags an unselected waypoint while analysis is pending", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  await page.addStyleTag({ url: `${origin}/src/App.css` });
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(
    async (file) =>
      (await import(file)).mountWorkspace(false, undefined, "", true),
    fixture
  );
  const field = page.locator('svg[aria-label="Field"]');
  await field.click({ position: { x: 200, y: 300 } });
  await field.click({ position: { x: 600, y: 300 } });
  await expect(
    page.getByRole("textbox", { name: "Waypoint 2 pose" })
  ).toBeVisible();
  await expect(
    page.getByRole("group", { name: "Geometry position" })
  ).toBeVisible();
  await page.evaluate(async (file) => {
    const workspace = await import(file);
    workspace.captureWorkspaceErrors();
    workspace.holdGeometryAnalysis();
  }, fixture);
  const first = field.getByRole("button", {
    name: "Select waypoint 1 on field"
  });
  await first.focus();
  await expect(first).toHaveCSS("outline-style", "none");
  await expect(first.locator("[data-waypoint-center]")).toHaveAttribute(
    "stroke",
    "white"
  );
  const box = await first.locator("circle").first().boundingBox();
  if (!box) throw new Error("Missing waypoint center");
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  const firstPose = page.getByRole("textbox", { name: "Waypoint 1 pose" });
  await expect(firstPose).toBeVisible();
  const original = await firstPose.innerText();
  await page.mouse.move(box.x + box.width / 2 + 40, box.y + box.height / 2);
  await page.mouse.up();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).pendingGeometryCount(),
        fixture
      )
    )
    .toBeGreaterThan(0);
  await expect(firstPose).toHaveText(original);
  await page.evaluate(
    async (file) => (await import(file)).releaseGeometryAnalysis(),
    fixture
  );
  await expect(firstPose).not.toHaveText(original);
  await expect(
    page.getByRole("button", { name: /Pose Waypoint [12]/ })
  ).toHaveCount(2);
  const position = page.getByRole("group", { name: "Geometry position" });
  await expect(position).toHaveCSS("outline-style", "none");

  await page.evaluate(
    async (file) => (await import(file)).holdGeometryAnalysis(),
    fixture
  );
  const second = field.getByRole("button", {
    name: "Select waypoint 2 on field"
  });
  const secondBox = await second.locator("circle").first().boundingBox();
  if (!secondBox) throw new Error("Missing second waypoint center");
  await page.mouse.move(
    secondBox.x + secondBox.width / 2,
    secondBox.y + secondBox.height / 2
  );
  await page.mouse.down();
  const secondPose = page.getByRole("textbox", { name: "Waypoint 2 pose" });
  await expect(secondPose).toBeVisible();
  const secondOriginal = await secondPose.innerText();
  const appearance = field.locator("[data-waypoint-appearance]").last();
  const initialTransform = await appearance.getAttribute("transform");
  const initialY = await appearance.evaluate(
    (element) =>
      (element as SVGGElement).transform.baseVal.consolidate()?.matrix.f
  );
  await page.mouse.move(
    secondBox.x + secondBox.width / 2 + 35,
    secondBox.y + secondBox.height / 2 + 20
  );
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).pendingGeometryCount(),
        fixture
      )
    )
    .toBeGreaterThan(0);
  await page.evaluate(
    async (file) => (await import(file)).releaseGeometryAnalysis(),
    fixture
  );
  await expect(appearance).not.toHaveAttribute(
    "transform",
    initialTransform ?? ""
  );
  await page.keyboard.down("Shift");
  await expect
    .poll(() =>
      appearance.evaluate(
        (element) =>
          (element as SVGGElement).transform.baseVal.consolidate()?.matrix.f
      )
    )
    .toBeCloseTo(initialY!);
  await page.keyboard.up("Shift");
  await page.mouse.up();
  await expect(secondPose).not.toHaveText(secondOriginal);
  const secondMoved = await secondPose.innerText();
  await expect(
    page.getByRole("button", { name: /Pose Waypoint [12]/ })
  ).toHaveCount(2);

  await page.evaluate(
    async (file) => (await import(file)).holdGeometryAnalysis(),
    fixture
  );
  const firstAgain = field.getByRole("button", {
    name: "Select waypoint 1 on field"
  });
  const firstBox = await firstAgain.locator("circle").first().boundingBox();
  if (!firstBox) throw new Error("Missing first waypoint center");
  await page.mouse.move(
    firstBox.x + firstBox.width / 2,
    firstBox.y + firstBox.height / 2
  );
  await page.mouse.down();
  await page.mouse.move(
    firstBox.x + firstBox.width / 2 + 30,
    firstBox.y + firstBox.height / 2
  );
  await page.mouse.up();
  await expect(firstPose).toBeVisible();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).pendingGeometryCount(),
        fixture
      )
    )
    .toBeGreaterThan(0);
  await firstPose.fill("Pose(4 m, 3 m, 0 rad)");
  await firstPose.press("Enter");
  await page.evaluate(
    async (file) => (await import(file)).releaseGeometryAnalysis(),
    fixture
  );
  await expect(firstPose).toHaveText("Pose(4 m, 3 m, 0 rad)");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).workspaceError(),
        fixture
      )
    )
    .toContain("The waypoint expression changed during the geometry edit.");

  await page.evaluate(
    async (file) => (await import(file)).lockGeometryComponents(true),
    fixture
  );
  const secondHeading = field
    .getByRole("button", { name: "Select waypoint 2 on field" })
    .locator("#rotateTarget1");
  const headingBox = await secondHeading.boundingBox();
  if (!headingBox) throw new Error("Missing unselected heading handle");
  await page.mouse.move(
    headingBox.x + headingBox.width / 2,
    headingBox.y + headingBox.height / 2
  );
  await page.mouse.down();
  await page.mouse.move(
    headingBox.x + headingBox.width / 2,
    headingBox.y + headingBox.height / 2 - 30
  );
  await page.mouse.up();
  await expect(
    page.getByRole("group", { name: "Geometry heading" })
  ).toHaveAttribute("aria-disabled", "true");
  const lockedPose = await secondPose.innerText();
  expect(lockedPose).toBe(secondMoved);
  await page.evaluate(
    async (file) => (await import(file)).lockGeometryComponents(false),
    fixture
  );
  await page.getByRole("button", { name: /Pose Waypoint 1/ }).click();
  const unlockedHeading = field
    .getByRole("button", { name: "Select waypoint 2 on field" })
    .locator("#rotateTarget1");
  const unlockedBox = await unlockedHeading.boundingBox();
  if (!unlockedBox) throw new Error("Missing unselected heading handle");
  await page.mouse.move(
    unlockedBox.x + unlockedBox.width / 2,
    unlockedBox.y + unlockedBox.height / 2
  );
  await page.mouse.down();
  await page.mouse.move(
    unlockedBox.x + unlockedBox.width / 2,
    unlockedBox.y + unlockedBox.height / 2 - 30
  );
  await page.mouse.up();
  await expect(secondPose).not.toHaveText(lockedPose);
});

test("active workspace saves and reopens schema-native waypoints", async ({
  page
}) => {
  const errors: string[] = [];
  page.on("pageerror", (error) => errors.push(error.message));
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    await (await import(file)).mountWorkspace(false, undefined, "", true);
  }, fixture);
  const field = page.locator('svg[aria-label="Field"]');
  await expect(field).toBeVisible({ timeout: 20000 });
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Field has no bounds");
  await field.click({
    position: { x: bounds.width * 0.6, y: bounds.height * 0.6 }
  });
  await expect(
    page.getByRole("button", { name: /Pose Waypoint 1/ })
  ).toBeVisible();
  const pose = page.getByRole("textbox", { name: "Waypoint 1 pose" });
  const poseSource = "Pose(2 m, 3 m, 0 rad)";
  await page.evaluate(
    async ({ file, source }) => {
      (await import(file)).holdAnalysis(source);
    },
    { file: fixture, source: poseSource }
  );
  await pose.fill("Pose(2 m, 3 m, 0 rad)");
  await pose.press("Enter");
  await expect
    .poll(() =>
      page.evaluate(
        async ({ file, source }) =>
          (await import(file)).pendingAnalysisCount(source),
        { file: fixture, source: poseSource }
      )
    )
    .toBeGreaterThan(0);
  await field.click({
    position: { x: bounds.width * 0.7, y: bounds.height * 0.7 }
  });
  await expect(
    page.getByRole("button", { name: /Pose Waypoint 2/ })
  ).toBeVisible();
  await page.evaluate(
    async ({ file, source }) => {
      (await import(file)).releaseAnalysis(source);
    },
    { file: fixture, source: poseSource }
  );
  await expect(field.locator("#waypointGroup0")).toHaveAttribute(
    "transform",
    /translate\(2, 3\)/
  );
  await page
    .getByRole("button", { name: "Heading Waypoint", exact: true })
    .last()
    .click();
  await expect(
    page.getByRole("button", { name: "Heading Waypoint", exact: true }).last()
  ).toHaveAttribute("aria-pressed", "true");
  await page.getByText("WAYPOINTS", { exact: true }).click();
  await page.keyboard.press("ArrowLeft");
  await expect(
    page.getByRole("textbox", { name: "Waypoint 1 pose" })
  ).toBeVisible();
  await page.keyboard.press("ArrowRight");
  await expect(
    page.getByRole("textbox", { name: "Waypoint 2 pose" })
  ).toBeVisible();
  await page.keyboard.press("g");
  await expect
    .poll(() =>
      page.evaluate(
        async () =>
          (await import("/src/document/DocumentManager.ts")).doc.pathlist
            .activePath.ui.upToDate
      )
    )
    .toBe(true);
  const animationTime = page.getByText(/0\.0.*1\.0/);
  await expect(animationTime).toBeVisible();
  const fieldBounds = await field.boundingBox();
  const timeBounds = await animationTime.boundingBox();
  expect(fieldBounds).not.toBeNull();
  expect(timeBounds).not.toBeNull();
  expect(timeBounds!.y).toBeGreaterThanOrEqual(
    fieldBounds!.y + fieldBounds!.height
  );
  await page.getByRole("button", { name: "Path gradients" }).click();
  await page.getByRole("menuitem").filter({ hasText: "Progress" }).click();
  await expect(field.locator("#toFlipPath line")).toHaveCount(10);
  await page.getByRole("button", { name: "Path gradients" }).click();
  await page.getByRole("menuitem").filter({ hasText: "None" }).click();
  await expect(field.locator("#toFlipPath polyline")).toHaveCount(1);
  await page.getByRole("button", { name: "View Layers" }).click();
  await page.getByRole("button", { name: "Samples", exact: true }).click();
  await page.getByRole("button", { name: "Grid", exact: true }).click();
  await page.getByRole("button", { name: "Flipped Trajectory" }).click();
  await expect(field.locator("#toFlipPath > circle")).toHaveCount(11);
  await expect(field.locator("#flippedPath")).toHaveAttribute(
    "transform",
    "rotate(180)"
  );
  await expect(field.locator("#grid")).toHaveCount(1);
  await page.getByRole("button", { name: "View Layers" }).click();
  await page.getByRole("button", { name: /Pose Waypoint 1/ }).click();
  const firstPose = page.getByRole("textbox", { name: "Waypoint 1 pose" });
  await firstPose.fill("Pose(4 m, 3 m, 0 rad)");
  await firstPose.press("Enter");
  const isFresh = () =>
    page.evaluate(
      async () =>
        (await import("/src/document/DocumentManager.ts")).doc.pathlist
          .activePath.ui.upToDate
    );
  await expect.poll(isFresh).toBe(false);
  await firstPose.fill(poseSource);
  await firstPose.press("Enter");
  await expect.poll(isFresh).toBe(true);
  await page.getByRole("button", { name: "Play Path Animation" }).click();
  await expect
    .poll(async () =>
      Number(
        await page
          .getByRole("slider", { name: "Path animation time" })
          .getAttribute("aria-valuenow")
      )
    )
    .toBeGreaterThan(0);
  await page.getByRole("button", { name: "Pause Path Animation" }).click();
  await page
    .getByRole("button", { name: "Max Linear Velocity", exact: true })
    .click();
  for (const [layer, index] of [
    ["first", 0],
    ["second", 1]
  ] as const) {
    const circle = field
      .locator(`#range-circles-add-${layer}-circles circle`)
      .nth(index);
    const box = await circle.boundingBox();
    if (!box) throw new Error("Missing constraint target");
    await page.mouse.click(box.x + box.width / 2, box.y + box.height / 2);
  }
  const maximum = page.getByRole("textbox", { name: "Max Velocity" });
  await maximum.fill("invalid(");
  await maximum.press("Enter");
  await page.getByRole("button", { name: "Event Marker", exact: true }).click();
  const markerTarget = field
    .locator('circle[fill="black"][fill-opacity="0.2"]')
    .first();
  const markerBox = await markerTarget.boundingBox();
  if (!markerBox) throw new Error("Missing marker target");
  await page.mouse.click(
    markerBox.x + markerBox.width / 2,
    markerBox.y + markerBox.height / 2
  );
  await page
    .getByRole("button", { name: "Pose Waypoint", exact: true })
    .first()
    .click();
  const name = page.getByRole("textbox", { name: "Name" });
  await name.fill("Intake");
  await name.press("Enter");
  const offset = page.getByRole("textbox", { name: "Offset" });
  await offset.fill("0.5 s");
  await offset.press("Enter");
  const fieldMarker = field.getByRole("button", {
    name: "Event marker Intake"
  });
  await expect(fieldMarker).toBeVisible();
  await expect(
    field.locator('#flippedPath use[href="#toFlipPath"]')
  ).toHaveCount(1);
  await offset.fill("bad(");
  await offset.press("Enter");
  await expect(
    page
      .getByRole("alert")
      .filter({ hasText: "Playback uses the last valid offset" })
  ).toContainText("Playback uses the last valid offset");
  await expect(fieldMarker).toBeVisible();
  await page.getByRole("checkbox", { name: "Enabled" }).uncheck();
  await expect(fieldMarker).toHaveCount(0);
  await page.getByRole("checkbox", { name: "Enabled" }).check();
  await expect(fieldMarker).toBeVisible();
  await page.getByRole("button", { name: /Pose Waypoint 1/ }).click();
  await fieldMarker.focus();
  await page.keyboard.press("Enter");
  await expect(page.getByRole("textbox", { name: "Offset" })).toBeVisible();
  await page.evaluate(
    async (file) => (await import(file)).holdAnalysis("2 s"),
    fixture
  );
  await offset.fill("2 s");
  await offset.press("Enter");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).pendingAnalysisCount("2 s"),
        fixture
      )
    )
    .toBeGreaterThan(0);
  await page.getByRole("button", { name: /Pose Waypoint 1/ }).click();
  await page.evaluate(
    async (file) => (await import(file)).releaseAnalysis("2 s"),
    fixture
  );
  await expect(fieldMarker).toBeVisible();
  await expect
    .poll(() =>
      page.evaluate(
        async () =>
          (await import("/src/document/DocumentManager.ts")).doc.pathlist
            .activePath.markers[0].from.offset.val
      )
    )
    .toBe(2);
  await page.getByRole("button", { name: "Save Project", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectory(),
        fixture
      )
    )
    .toMatchObject({
      version: 4,
      params: {
        waypoints: [
          {
            pose: {
              exp: "Pose(2 m, 3 m, 0 rad)",
              val: { translation: { x: 2, y: 3 }, rotation: { radians: 0 } }
            }
          },
          {
            pose: { exp: expect.stringContaining("Pose(") },
            fixTranslation: false,
            fixHeading: true
          }
        ],
        constraints: expect.arrayContaining([
          expect.objectContaining({
            data: expect.objectContaining({
              type: "MaxLinearVelocity",
              max: expect.objectContaining({ exp: "invalid(" })
            })
          })
        ])
      },
      output: { intervals: [10], trajectory: { samples: expect.any(Array) } },
      events: [
        expect.objectContaining({
          name: "Intake",
          from: expect.objectContaining({
            targetTime: 0,
            offset: { exp: "2 s", val: 2 }
          })
        })
      ]
    });
  await page.getByText("Intake", { exact: true }).click();
  await page.getByRole("textbox", { name: "Offset" }).fill("bad(");
  await page.getByRole("textbox", { name: "Offset" }).press("Enter");
  await page.getByRole("button", { name: /Pose Waypoint 1/ }).click();
  await expect(
    page.getByRole("alert").filter({ hasText: "Invalid expression" })
  ).toContainText("Invalid expression");
  await expect(page.getByLabel("Intake", { exact: true })).toBeVisible();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectory(),
        fixture
      )
    )
    .toMatchObject({
      events: [{ from: { offset: { exp: "bad(", val: 2 } } }]
    });
  await page.getByLabel("Intake", { exact: true }).click();
  await page.getByRole("slider", { name: "Anchor" }).focus();
  await page.keyboard.press("End");
  await page.keyboard.press("End");
  await page.getByRole("button", { name: /Heading Waypoint 2/ }).focus();
  await page.keyboard.press("Space");
  await page.keyboard.press("ArrowUp");
  await page.keyboard.press("Space");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectory(),
        fixture
      )
    )
    .toMatchObject({
      events: [{ from: { target: "last", targetTime: 0 } }]
    });
  await page.keyboard.press("Control+z");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectory(),
        fixture
      )
    )
    .toMatchObject({
      events: [{ from: { target: "last", targetTime: 1 } }]
    });
  await page.keyboard.press("Control+y");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectory(),
        fixture
      )
    )
    .toMatchObject({
      events: [{ from: { target: "last", targetTime: 0 } }]
    });
  await page.getByText("WAYPOINTS", { exact: true }).click();
  await page.keyboard.press("Control+n");
  await expect(page.getByRole("button", { name: /Waypoint 1/ })).toHaveCount(0);
  await page.keyboard.press("Control+o");
  await expect(page.getByRole("button", { name: /Waypoint 1/ })).toBeVisible();
  await expect(page.getByText("Max Velo", { exact: true })).toBeVisible();
  await expect(page.getByText("Intake", { exact: true })).toBeVisible();
  const frame = field.locator("#rootFrame");
  const beforeZoom = await frame.getAttribute("transform");
  await page.mouse.move(
    bounds.x + bounds.width / 2,
    bounds.y + bounds.height / 2
  );
  await page.mouse.wheel(0, -300);
  await expect(frame).not.toHaveAttribute("transform", beforeZoom ?? "");
  // d3 ends a wheel gesture after 150 ms.
  await page.waitForTimeout(200);
  const wheelZoom = await frame.getAttribute("transform");
  await page.getByRole("button", { name: "Zoom to fit trajectory" }).click();
  expect(errors).toEqual([]);
  await expect(frame).not.toHaveAttribute("transform", wheelZoom ?? "");
  expect(errors).toEqual([]);
});

test("toolbar places waypoint types and anchors constraints and markers", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    await (await import(file)).mountWorkspace(false, undefined, "", true);
  }, fixture);
  const field = page.locator('svg[aria-label="Field"]');
  await expect(field).toBeVisible();
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Field has no bounds");
  await expect(
    page.getByRole("button", { name: "Pose Waypoint", exact: true })
  ).toHaveCSS("color", "rgb(255, 197, 47)");
  await expect(
    page.getByRole("button", { name: "Translation Waypoint", exact: true })
  ).toHaveCSS("color", "rgb(125, 115, 231)");
  for (const [index, name] of [
    "Pose Waypoint",
    "Translation Waypoint",
    "Empty Waypoint",
    "Heading Waypoint"
  ].entries()) {
    if (index > 0) {
      await page.getByRole("button", { name, exact: true }).first().click();
    }
    await field.click({
      position: {
        x: bounds.width * (0.25 + 0.15 * index),
        y: bounds.height * 0.7
      }
    });
    await expect(
      page.getByRole("button", { name: new RegExp(`${name}.*${index + 1}`) })
    ).toBeVisible();
  }
  await expect(
    field.locator("#waypointGroup0 [data-waypoint-bumpers]")
  ).toBeVisible();
  await expect(field.locator("#dragTarget0")).toHaveAttribute("fill", "green");
  await page.getByRole("button", { name: /Pose Waypoint 1/ }).click();
  await expect(field.locator("#dragTarget3")).toHaveAttribute("stroke", "red");
  await expect(field.locator("#rotateTarget3")).toBeVisible();

  await page.getByRole("button", { name: "Point At", exact: true }).click();
  await expect(
    page.getByRole("button", { name: "Point At", exact: true })
  ).toHaveCSS("color", "rgb(255, 197, 47)");
  for (const [layer, index] of [
    ["first", 1],
    ["second", 2]
  ] as const) {
    const circle = field
      .locator(`#range-circles-add-${layer}-circles circle`)
      .nth(index);
    const box = await circle.boundingBox();
    if (!box) throw new Error("Missing constraint target");
    await page.mouse.click(box.x + box.width / 2, box.y + box.height / 2);
  }
  await page.getByRole("slider", { name: "Constraint scope end" }).focus();
  await page.keyboard.press("ArrowRight");
  await page.getByRole("button", { name: "Event Marker", exact: true }).click();
  const markerTarget = field
    .locator('circle[fill="black"][fill-opacity="0.2"]')
    .nth(2);
  const markerBox = await markerTarget.boundingBox();
  if (!markerBox) throw new Error("Missing marker target");
  await page.mouse.click(
    markerBox.x + markerBox.width / 2,
    markerBox.y + markerBox.height / 2
  );
  const constraint = page
    .getByText("Point At", { exact: true })
    .last()
    .locator("..")
    .locator("..");
  await expect(constraint).toContainText("2-4");
  await constraint.getByRole("button", { name: "Toggle Constraint" }).click();
  await constraint.click();
  await expect(
    constraint.getByTestId("CheckBoxOutlineBlankOutlinedIcon")
  ).toBeVisible();
  await expect(
    page.getByRole("slider", { name: "Constraint scope start" })
  ).toHaveAttribute("aria-valuenow", "2");
  await expect(
    page.getByRole("slider", { name: "Constraint scope end" })
  ).toHaveAttribute("aria-valuenow", "4");
  await page
    .getByRole("slider", { name: "Constraint scope start" })
    .press("Home");
  await page
    .getByRole("slider", { name: "Constraint scope start" })
    .press("Home");
  await expect(
    page.getByRole("slider", { name: "Constraint scope start" })
  ).toHaveAttribute("aria-valuenow", "0");
  await page
    .getByRole("slider", { name: "Constraint scope start" })
    .press("ArrowRight");
  await page
    .getByRole("slider", { name: "Constraint scope start" })
    .press("ArrowRight");
  await expect(
    page.getByRole("slider", { name: "Constraint scope start" })
  ).toHaveAttribute("aria-valuenow", "2");
  await constraint.getByRole("button", { name: "Toggle Constraint" }).click();
  await expect(constraint.getByTestId("CheckBoxOutlinedIcon")).toBeVisible();
  await page.getByRole("button", { name: "Save Project", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectory(),
        fixture
      )
    )
    .toMatchObject({
      params: {
        waypoints: [
          { fixTranslation: true, fixHeading: true },
          { fixTranslation: true, fixHeading: false },
          { fixTranslation: false, fixHeading: false },
          { fixTranslation: false, fixHeading: true }
        ],
        constraints: expect.arrayContaining([
          expect.objectContaining({
            data: expect.objectContaining({ type: "PointAt" })
          })
        ])
      },
      events: [expect.objectContaining({ name: "Marker" })]
    });
  const saved = await page.evaluate(
    async (file) => (await import(file)).savedTrajectory(),
    fixture
  );
  const points = saved.params.waypoints;
  const savedConstraint = saved.params.constraints.find(
    (item: { data: { type: string } }) => item.data.type === "PointAt"
  );
  expect(savedConstraint.from).toEqual({ uuid: points[1].uuid });
  expect(savedConstraint.to).toEqual({ uuid: points[3].uuid });
  expect(saved.events[0].from.target).toEqual({ uuid: points[2].uuid });
});

test("dragging sidebar waypoints preserves identity and supports undo", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    await (await import(file)).mountWorkspace(false, undefined, "", true);
  }, fixture);
  const field = page.locator('svg[aria-label="Field"]');
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Field has no bounds");
  for (const x of [0.3, 0.5, 0.7]) {
    await field.click({
      position: { x: bounds.width * x, y: bounds.height / 2 }
    });
  }
  await page.getByRole("button", { name: "Event Marker", exact: true }).click();
  const marker = field
    .locator('circle[fill="black"][fill-opacity="0.2"]')
    .first();
  const markerBox = await marker.boundingBox();
  if (!markerBox) throw new Error("Missing marker target");
  await page.mouse.click(
    markerBox.x + markerBox.width / 2,
    markerBox.y + markerBox.height / 2
  );
  await page.getByRole("button", { name: "Point At", exact: true }).click();
  for (const [layer, index] of [
    ["first", 0],
    ["second", 1]
  ] as const) {
    const circle = field
      .locator(`#range-circles-add-${layer}-circles circle`)
      .nth(index);
    const box = await circle.boundingBox();
    if (!box) throw new Error("Missing constraint target");
    await page.mouse.click(box.x + box.width / 2, box.y + box.height / 2);
  }
  await page.getByRole("slider", { name: "Constraint scope end" }).focus();
  await page.keyboard.press("ArrowRight");
  await page.getByRole("button", { name: "Save Project", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file)).savedTrajectory()?.params.waypoints.length,
        fixture
      )
    )
    .toBe(3);
  const before = await page.evaluate(
    async (file) => (await import(file)).savedTrajectory(),
    fixture
  );
  const source = page.getByRole("button", { name: /Pose Waypoint 1/ });
  const target = page.getByRole("button", { name: /Pose Waypoint 3/ });
  const from = await source.boundingBox();
  const to = await target.boundingBox();
  if (!from || !to) throw new Error("Waypoint list has no bounds");
  await page.mouse.move(from.x + 30, from.y + from.height / 2);
  await page.mouse.down();
  await page.mouse.move(to.x + 18, to.y + to.height - 2, { steps: 12 });
  await page.mouse.up();
  await expect
    .poll(async () => {
      const saved = await page.evaluate(
        async (file) => (await import(file)).savedTrajectory(),
        fixture
      );
      return saved.params.waypoints.map(
        (point: { uuid: string }) => point.uuid
      );
    })
    .toEqual([
      before.params.waypoints[1].uuid,
      before.params.waypoints[2].uuid,
      before.params.waypoints[0].uuid
    ]);
  const reordered = await page.evaluate(
    async (file) => (await import(file)).savedTrajectory(),
    fixture
  );
  expect(reordered.events[0].from.target).toEqual({
    uuid: before.params.waypoints[0].uuid
  });
  const constraint = reordered.params.constraints.find(
    (item: { data: { type: string } }) => item.data.type === "PointAt"
  );
  expect(constraint.from).toEqual({ uuid: before.params.waypoints[0].uuid });
  expect(constraint.to).toEqual({ uuid: before.params.waypoints[2].uuid });
  await page.keyboard.press("Control+z");
  await expect
    .poll(async () => {
      const saved = await page.evaluate(
        async (file) => (await import(file)).savedTrajectory(),
        fixture
      );
      return saved.params.waypoints.map(
        (point: { uuid: string }) => point.uuid
      );
    })
    .toEqual(
      before.params.waypoints.map((point: { uuid: string }) => point.uuid)
    );
});

test("robot summary evaluates current configuration and labels stale previews", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/robotConfigSummaryFixture.tsx";
  await page.evaluate(async (file) => {
    (await import(file)).mountRobotConfigSummary();
  }, fixture);
  const summary = page.getByRole("region", {
    name: "Robot configuration summary"
  });
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).evaluationPending(),
        fixture
      )
    )
    .toBe(true);
  await page.evaluate(
    async (file) => (await import(file)).finishEvaluation(),
    fixture
  );
  await expect(summary).toContainText("Mass: 50 kg");
  await expect(summary).toContainText("Track width: 0.6 m");
  await page.getByRole("button", { name: "Invalid source" }).click();
  await expect(summary).toContainText("previous valid robot configuration");
  await expect(summary).toContainText("Mass: 50 kg");
  await page.getByRole("button", { name: "Updated source" }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).evaluationPending(),
        fixture
      )
    )
    .toBe(true);
  await expect(summary).toContainText("previous valid robot configuration");
  await page.evaluate(
    async (file) => (await import(file)).finishEvaluation(),
    fixture
  );
  await expect(summary).toContainText("Mass: 75 kg");
  await expect(summary).not.toContainText("previous valid robot configuration");
});

test("waypoint handles commit evaluated poses and reject stale edits", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  await page.evaluate(async () => {
    const fixture = "/tests/waypointHandlesFixture.tsx";
    const { mountWaypointHandles } = await import(fixture);
    mountWaypointHandles();
  });
  const handle = page.getByRole("group", { name: "Geometry position" });
  await expect(handle).toBeVisible();
  await expect(handle).toHaveAttribute("data-waypoint-center");
  expect(await handle.evaluate((element) => element.tagName)).toBe("circle");
  await handle.focus();
  await handle.press("ArrowRight");
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const fixture = "/tests/waypointHandlesFixture.tsx";
        return (await import(fixture)).editPending();
      })
    )
    .toBe(true);
  await page.evaluate(async () => {
    const fixture = "/tests/waypointHandlesFixture.tsx";
    (await import(fixture)).finishWaypointEdit();
  });
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const fixture = "/tests/waypointHandlesFixture.tsx";
        return (await import(fixture)).waypointPose();
      })
    )
    .toEqual({
      exp: "Pose(1 m, 0 m, 0 rad)",
      val: { translation: { x: 1, y: 0 }, rotation: { radians: 0 } }
    });

  await expect(handle).toBeVisible();
  await handle.focus();
  await handle.press("ArrowRight");
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const fixture = "/tests/waypointHandlesFixture.tsx";
        return (await import(fixture)).editPending();
      })
    )
    .toBe(true);
  await page.getByRole("button", { name: "Change waypoint" }).click();
  await page.evaluate(async () => {
    const fixture = "/tests/waypointHandlesFixture.tsx";
    (await import(fixture)).finishWaypointEdit();
  });
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const fixture = "/tests/waypointHandlesFixture.tsx";
        return (await import(fixture)).waypointEditError();
      })
    )
    .toContain("changed during the geometry edit");
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const fixture = "/tests/waypointHandlesFixture.tsx";
        return (await import(fixture)).waypointPose().exp;
      })
    )
    .toBe("Pose(2 m, 0 m, 0 rad)");
  await expect(handle).toBeVisible();
  await page.getByRole("button", { name: "Edit draft" }).click();
  await expect(handle).toHaveCount(0);
});

test("legacy waypoint handle previews pointer drags and honors locked components", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  const fixture = "/tests/waypointHandlesFixture.tsx";
  await page.goto(`${origin}/test`);
  await page.evaluate(async (file) => {
    (await import(file)).mountWaypointHandles();
  }, fixture);
  const handle = page.getByRole("group", { name: "Geometry position" });
  await expect(handle).toBeVisible();
  const initial = await page
    .locator("[data-waypoint-appearance]")
    .getAttribute("transform");
  const box = await handle.boundingBox();
  if (!box) throw new Error("Waypoint handle has no bounds");
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2 + 40, box.y + box.height / 2);
  await expect(page.locator("[data-waypoint-appearance]")).not.toHaveAttribute(
    "transform",
    initial ?? ""
  );
  await page.mouse.up();
  await expect
    .poll(() =>
      page.evaluate(async (file) => (await import(file)).editPending(), fixture)
    )
    .toBe(true);
  await page.evaluate(async (file) => {
    (await import(file)).finishWaypointEdit();
  }, fixture);
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).waypointPose().exp,
        fixture
      )
    )
    .toBe("Pose(1 m, 0 m, 0 rad)");

  const heading = page.getByRole("group", { name: "Geometry heading" });
  await expect(heading).toBeVisible();
  await expect(heading).toHaveAttribute("data-waypoint-heading");
  expect(await heading.evaluate((element) => element.tagName)).toBe("polygon");
  const headingBox = await heading.boundingBox();
  if (!headingBox) throw new Error("Heading handle has no bounds");
  const beforeRotation = await page
    .locator("[data-waypoint-appearance]")
    .getAttribute("transform");
  await page.mouse.move(
    headingBox.x + headingBox.width / 2,
    headingBox.y + headingBox.height / 2
  );
  await page.mouse.down();
  await page.mouse.move(
    headingBox.x + headingBox.width / 2,
    headingBox.y + headingBox.height / 2 - 40
  );
  await expect(page.locator("[data-waypoint-appearance]")).not.toHaveAttribute(
    "transform",
    beforeRotation ?? ""
  );
  await page.mouse.up();
  await expect
    .poll(() =>
      page.evaluate(async (file) => (await import(file)).editPending(), fixture)
    )
    .toBe(true);
  await page.evaluate(async (file) => {
    (await import(file)).finishWaypointEdit();
  }, fixture);

  await page.reload();
  await page.evaluate(async (file) => {
    (await import(file)).mountWaypointHandles(true);
  }, fixture);
  const locked = page.getByRole("group", { name: "Geometry position" });
  await expect(locked).toHaveAttribute("aria-disabled", "true");
  await expect(
    page.getByRole("group", { name: "Geometry heading" })
  ).toHaveAttribute("aria-disabled", "true");
  await expect(locked).toHaveAttribute("tabindex", "-1");
});

test("the whole-pose editor retains invalid drafts and cached values", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  await page.evaluate(async () => {
    const fixture = "/tests/deletePathFixture.ts";
    const { mountWaypointEditor } = await import(fixture);
    mountWaypointEditor();
  });
  const pose = page.getByRole("textbox", { name: "Waypoint 1 pose" });
  await pose.fill("Pose(");
  await pose.press("Enter");
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const fixture = "/tests/deletePathFixture.ts";
        const { waypointEditorState } = await import(fixture);
        return waypointEditorState().pose;
      })
    )
    .toEqual({
      exp: "Pose(",
      val: { translation: { x: 0, y: 0 }, rotation: { radians: 0 } }
    });
});

test("waypoint identities and references survive reload and duplication", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const result = await page.evaluate(async () => {
    const fixture = "/tests/deletePathFixture.ts";
    const { exerciseWaypointIdentities } = await import(fixture);
    return exerciseWaypointIdentities();
  });
  expect(result.after.first).toBe(result.before.first);
  expect(result.after.second).toBe(result.before.second);
  expect(result.after.constraint?.from).toEqual({ uuid: result.before.second });
  expect(result.after.missing?.from).toEqual({ uuid: result.before.missing });
  expect(result.after.markerTarget).toEqual({ uuid: result.before.first });
  expect(result.after.markerTime).toBe(4);
  expect(result.duplicate.first).not.toBe(result.before.first);
  expect(result.duplicate.second).not.toBe(result.before.second);
  expect(result.duplicate.constraint?.uuid).not.toBe(result.before.constraint);
  expect(result.duplicate.constraint?.from).toEqual({
    uuid: result.duplicate.second
  });
  expect(result.duplicate.missing?.from).toEqual({
    uuid: result.before.missing
  });
  expect(result.duplicate.markerTarget).toEqual({
    uuid: result.duplicate.first
  });
});

test("a failed trajectory deletion remains retryable", async ({ page }) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    const workspace = await import(file);
    await workspace.mountWorkspace(true, undefined, "", true);
    workspace.setTrajectoryDeletesFail(true);
  }, fixture);
  await expect(page.locator('input[value="RequestedPath"]')).toBeVisible();
  await page.getByRole("button", { name: "Delete Path" }).click();
  const retry = page.getByRole("button", {
    name: "Error while Saving. Click to retry."
  });
  await expect(retry).toBeEnabled();
  expect(
    await page.evaluate(
      async (file) => (await import(file)).savedTrajectoryNames(),
      fixture
    )
  ).toEqual(["Requested.traj"]);
  await page.evaluate(
    async (file) => (await import(file)).setTrajectoryDeletesFail(false),
    fixture
  );
  await retry.click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectoryNames(),
        fixture
      )
    )
    .toEqual([]);
});

test("save failures remain visible and retryable after stale completions", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><div id="root"></div><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const fixture = "/tests/workspaceFixture.tsx";
  await page.evaluate(async (file) => {
    const workspace = await import(file);
    await workspace.mountWorkspace(true, undefined, "", true);
    workspace.holdProjectWrites();
  }, fixture);
  const firstName = page.locator('input[value="RequestedPath"]');
  await firstName.dblclick();
  await firstName.fill("First");
  await page.keyboard.press("Enter");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).pendingProjectWriteCount(),
        fixture
      )
    )
    .toBe(1);
  const secondName = page.locator('input[value="First"]');
  await secondName.dblclick();
  await secondName.fill("Second");
  await page.keyboard.press("Enter");
  await page.evaluate(async (file) => {
    const workspace = await import(file);
    workspace.releaseProjectWrites();
    workspace.setProjectWritesFail(true);
  }, fixture);
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).projectWriteFailureCount(),
        fixture
      )
    )
    .toBeGreaterThan(0);
  const retry = page.getByRole("button", {
    name: "Error while Saving. Click to retry."
  });
  await expect(retry).toBeEnabled();
  await page.evaluate(
    async (file) => (await import(file)).setProjectWritesFail(false),
    fixture
  );
  await retry.click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectoryNames(),
        fixture
      )
    )
    .toEqual(["Second.traj"]);
});

test("a failed root transition preserves the open project", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const result = await page.evaluate(async () => {
    const fixture = "/tests/deletePathFixture.ts";
    const { exerciseFailedProjectSwitch } = await import(fixture);
    return exerciseFailedProjectSwitch();
  });
  expect(result).toEqual({
    rejected: true,
    rootAttempted: true,
    projectUnchanged: true,
    pathsUnchanged: true,
    locationUnchanged: true,
    saveAllRejected: true
  });
});

test("queued stale writes cannot reach a new project root", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const result = await page.evaluate(async () => {
    const fixture = "/tests/deletePathFixture.ts";
    const { exerciseQueuedRootGuard } = await import(fixture);
    return exerciseQueuedRootGuard();
  });
  expect(result).toEqual({ writes: ["old"], root: "new", staleRejected: true });
});

test("queued stale writes cannot reach another project in the same directory", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const result = await page.evaluate(async () => {
    const fixture = "/tests/deletePathFixture.ts";
    const { exerciseQueuedRootGuard } = await import(fixture);
    return exerciseQueuedRootGuard(true);
  });
  expect(result).toEqual({ writes: ["old"], root: "old", staleRejected: true });
});

test("a project transition flushes pending edits before changing roots", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const calls = await page.evaluate(async () => {
    const fixture = "/tests/deletePathFixture.ts";
    const { exerciseTransitionFlush } = await import(fixture);
    return exerciseTransitionFlush();
  });
  expect(calls).toEqual([
    "project",
    "variables",
    "trajectory:LatestEdit",
    "root"
  ]);
});

test("edits made during a transition prevent the project switch", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const result = await page.evaluate(async () => {
    const fixture = "/tests/deletePathFixture.ts";
    const { exerciseEditDuringTransition } = await import(fixture);
    return exerciseEditDuringTransition();
  });
  expect(result).toEqual({
    rejected: true,
    rootChanged: false,
    editRetained: true
  });
});

test("edits during a root change restore the previous root", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const result = await page.evaluate(async () => {
    const fixture = "/tests/deletePathFixture.ts";
    const { exerciseEditDuringRootChange } = await import(fixture);
    return exerciseEditDuringRootChange();
  });
  expect(result).toEqual({
    rejected: true,
    roots: ["other", "project"],
    editRetained: true
  });
});

test("editing while a project opens preserves the current document", async ({
  page
}) => {
  await page.route(`${origin}/test`, (route) =>
    route.fulfill({
      contentType: "text/html",
      body: `<!doctype html><script type="module">
        import RefreshRuntime from "/@react-refresh";
        RefreshRuntime.injectIntoGlobalHook(window);
        window.$RefreshReg$ = () => {};
        window.$RefreshSig$ = () => (type) => type;
        window.__vite_plugin_react_preamble_installed__ = true;
      </script>`
    })
  );
  await page.goto(`${origin}/test`);
  const result = await page.evaluate(async () => {
    const fixture = "/tests/deletePathFixture.ts";
    const { exerciseEditDuringOpen } = await import(fixture);
    return exerciseEditDuringOpen();
  });
  expect(result).toEqual({
    rejected: true,
    roots: ["other", "project"],
    editRetained: true
  });
});
