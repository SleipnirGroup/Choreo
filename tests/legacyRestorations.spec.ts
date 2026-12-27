import { expect, test, type Page } from "@playwright/test";
import { createServer, type ViteDevServer } from "vite";

let server: ViteDevServer;
let origin: string;
const fixture = "/tests/workspaceFixture.tsx";

test.beforeAll(async () => {
  server = await createServer({
    logLevel: "error",
    server: {
      host: "127.0.0.1",
      port: 0,
      strictPort: false,
      watch: { ignored: ["**"] }
    },
    optimizeDeps: { entries: ["tests/workspaceFixture.tsx"] }
  });
  await server.listen();
  const address = server.httpServer?.address();
  if (!address || typeof address === "string")
    throw new Error("Missing Vite address");
  origin = `http://127.0.0.1:${address.port}`;
});

test.afterAll(async () => {
  await server.close();
});

async function mount(page: Page, requested = false) {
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
  await page.evaluate(
    async ({ file, requested }) => {
      await (await import(file)).mountWorkspace(requested);
    },
    { file: fixture, requested }
  );
  await expect(page.getByRole("button", { name: "Main Menu" })).toBeVisible();
}

async function addWaypoints(page: Page, count: number) {
  const field = page.getByLabel("Field", { exact: true });
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Field has no bounds");
  for (let index = 0; index < count; index++) {
    await field.click({
      position: {
        x: bounds.width * (0.25 + 0.18 * index),
        y: bounds.height * 0.7
      }
    });
  }
  return field;
}

test("filters and sorts paths without changing project order", async ({
  page
}) => {
  await mount(page);
  await page.getByRole("button", { name: "Add Path" }).click();
  await page.getByRole("button", { name: "Add Path" }).click();
  await page.getByRole("button", { name: "Rename NewPath3" }).click();
  const name = page.getByRole("textbox", { name: "Path name" });
  await name.fill("Alpha");
  await name.press("Enter");

  const paths = page.getByRole("region", { name: "Paths" });
  const names = paths.getByRole("button", {
    name: /^(NewPath|NewPath2|Alpha)$/
  });
  await expect(names).toHaveText(["NewPath", "NewPath2", "Alpha"]);
  await page.getByRole("button", { name: "Sort paths alphabetically" }).click();
  await expect(names).toHaveText(["Alpha", "NewPath", "NewPath2"]);

  const search = page.getByRole("textbox", { name: "Search paths" });
  await search.fill("path2");
  await expect(names).toHaveText(["NewPath2"]);
  await page.getByRole("button", { name: "Regex search" }).click();
  await search.fill("^(Alpha|NewPath)$");
  await expect(names).toHaveText(["Alpha", "NewPath"]);
  await search.fill("[");
  await expect(page.getByText("Invalid regular expression")).toBeVisible();
  await page.getByRole("button", { name: "Clear path search" }).click();
  await page.getByRole("button", { name: "Sort paths alphabetically" }).click();
  await expect(names).toHaveText(["NewPath", "NewPath2", "Alpha"]);
});

test("resizes the sidebar within its supported bounds", async ({ page }) => {
  await mount(page);
  const handle = page.getByRole("separator", { name: "Resize sidebar" });
  const bounds = await handle.boundingBox();
  if (!bounds) throw new Error("Missing sidebar resize handle");
  await page.mouse.move(bounds.x + bounds.width / 2, bounds.y + 20);
  await page.mouse.down();
  await page.mouse.move(450, bounds.y + 20);
  await page.mouse.up();
  await expect
    .poll(() =>
      page.evaluate(() =>
        document.documentElement.style.getPropertyValue("--sidebar-width")
      )
    )
    .toBe("450px");
});

test("expression inputs show an underline without value previews", async ({
  page
}) => {
  await mount(page);
  await addWaypoints(page, 1);
  const pose = page.getByRole("textbox", { name: "Waypoint 1 pose" });
  await expect(pose).toHaveCSS("border-bottom-style", "solid");
  await expect(pose).toHaveCSS("border-bottom-width", "1px");
  await expect(page.getByLabel("Expression preview")).toHaveCount(0);
  await pose.fill("invalid");
  await expect(pose).toHaveAttribute("aria-invalid", "true");
  await expect(
    page.getByText("Invalid expression", { exact: true })
  ).toBeVisible();
  await expect(pose).toHaveCSS("border-bottom-width", "2px");
  await expect(page.getByLabel("Expression preview")).toHaveCount(0);
  await page.getByRole("button", { name: "Variables", exact: true }).click();
  const variables = page.getByRole("textbox", {
    name: "Variables and robot configuration"
  });
  await expect(variables).toHaveCSS("border-bottom-style", "none");
});

test("shows generated automatic intervals while preserving the manual value", async ({
  page
}) => {
  await mount(page);
  await addWaypoints(page, 2);
  await page.getByRole("button", { name: "Waypoint 1", exact: true }).click();
  const intervals = page.getByRole("textbox", { name: "Intervals" });
  const override = page.getByRole("checkbox", { name: "Intervals override" });
  await expect(intervals).toHaveValue("");
  await override.check();
  await expect(intervals).toHaveValue("10");
  await intervals.fill("14");
  await intervals.press("Enter");
  await override.uncheck();
  await expect(intervals).toHaveValue("");
  await page.getByRole("button", { name: "Generate", exact: true }).click();
  await expect(intervals).toHaveValue("10");
  await override.check();
  await expect(intervals).toHaveValue("14");
  await override.uncheck();
  await expect(intervals).toHaveValue("10");
  await page.getByRole("button", { name: "Save project", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file)).savedTrajectory()?.params.waypoints[0].intervals,
        fixture
      )
    )
    .toBe(14);
  await page.getByRole("button", { name: "Delete waypoint 2" }).click();
  await addWaypoints(page, 1);
  await page.getByRole("button", { name: "Waypoint 1", exact: true }).click();
  await expect(intervals).toHaveValue("");
});

test("restores menu diagnostics, inline rename and path dt", async ({
  page
}) => {
  await mount(page, true);
  const name = page.getByRole("button", { name: "RequestedPath", exact: true });
  await expect(name).toBeVisible();
  await name.dblclick();
  const input = page.getByRole("textbox", { name: "Path name" });
  await input.fill("Renamed");
  await input.press("Enter");
  await expect(
    page.getByRole("button", { name: "Renamed", exact: true })
  ).toBeVisible();
  await page.getByRole("button", { name: "Path config Renamed" }).click();
  const dt = page.getByRole("textbox", { name: "dt", exact: true });
  await dt.fill("0.1 s");
  await dt.press("Enter");
  await page.getByRole("button", { name: "Save project", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file)).savedTrajectoryByName("Renamed")?.params.targetDt
            .exp,
        fixture
      )
    )
    .toBe("0.1 s");
  await page.getByRole("button", { name: "Main Menu" }).click();
  await expect(page.getByText(/^Choreo v/)).toBeVisible();
  await expect(page.getByText("Project saved at")).toBeVisible();
  await page.getByText("Export Diagnostic Report").click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).capturedDiagnosticReport(),
        fixture
      )
    )
    .toMatchObject({
      project: { version: 4 },
      trajectories: [expect.objectContaining({ name: "Renamed" })]
    });
});

test("places segment constraints with editable geometry and focus filtering", async ({
  page
}) => {
  await mount(page);
  const field = await addWaypoints(page, 3);
  await page.getByRole("button", { name: "Point At", exact: true }).click();
  await field
    .getByRole("button", { name: "Place constraint on segment 1-2" })
    .click();
  await expect(field.getByLabel("Constraint range overlay")).toBeVisible();
  await page.getByRole("button", { name: "Pose Waypoint" }).click();
  const position = field.getByRole("group", { name: "Geometry position" });
  await expect(position).toBeVisible();
  await position.focus();
  await position.press("ArrowRight");
  await page.getByRole("button", { name: "Save project", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file))
            .savedTrajectory()
            ?.params.constraints.find(
              (item: { data: { type: string } }) => item.data.type === "PointAt"
            )?.data.target.exp,
        fixture
      )
    )
    .toBe("Translation(0.1 m, 0 m)");
  await page.getByRole("button", { name: "View layers" }).click();
  await page.getByRole("button", { name: "Focus", exact: true }).click();
  const start = page.getByRole("slider", { name: "Visible waypoint start" });
  await start.focus();
  await start.press("ArrowRight");
  await expect(field.locator("[data-waypoint-appearance]")).toHaveCount(2);
});

test("restores waypoint hotkeys and field context actions", async ({
  page
}) => {
  await mount(page);
  const field = await addWaypoints(page, 2);
  const pose = page.getByRole("textbox", { name: "Waypoint 2 pose" });
  const before = await pose.textContent();
  await page.keyboard.press("a");
  await expect.poll(() => pose.textContent()).not.toBe(before);
  const current = Number(
    (await pose.textContent())?.match(/^Pose\(([-.\d]+)/)?.[1]
  );
  expect(Number.isFinite(current)).toBe(true);
  await page.keyboard.press("a");
  await page.keyboard.press("a");
  await page.keyboard.press("a");
  await expect
    .poll(async () =>
      Number((await pose.textContent())?.match(/^Pose\(([-.\d]+)/)?.[1])
    )
    .toBeCloseTo(current - 0.3, 5);
  await page.keyboard.press("Shift+3");
  await expect(field.locator('[data-waypoint-mode="empty"]')).toHaveCount(1);
  await expect(page.getByLabel("Invalid endpoint waypoint")).toBeVisible();
  await page.getByRole("button", { name: "Waypoint 1", exact: true }).click();
  await page.getByRole("button", { name: "Waypoint 2", exact: true }).hover();
  await expect(
    field.locator('[data-waypoint-mode="empty"] [data-waypoint-center]')
  ).toHaveAttribute("stroke", "white");
  await page.keyboard.press("5");
  await expect(
    page.getByRole("button", { name: "Stop Point", exact: true })
  ).toHaveAttribute("aria-pressed", "true");
  await page.keyboard.press("Escape");
  await expect(
    page.getByRole("button", { name: "Stop Point", exact: true })
  ).toHaveAttribute("aria-pressed", "false");
  await page.keyboard.press("z");
  await expect(
    page.getByRole("textbox", { name: "Waypoint 1 pose" })
  ).toBeVisible();
  await page.keyboard.press("f");
  await expect(
    page.getByRole("button", { name: "Waypoint 3", exact: true })
  ).toBeVisible();
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Field has no bounds");
  await field.click({
    button: "right",
    position: { x: bounds.width * 0.7, y: bounds.height * 0.35 }
  });
  await page
    .getByRole("menuitem", { name: "Add Translation Waypoint" })
    .click();
  await expect(
    page.getByRole("button", { name: "Waypoint 4", exact: true })
  ).toBeVisible();
});

test("folder chooser applies Java settings without an Apply button", async ({
  page
}) => {
  await mount(page, true);
  await expect(
    page.getByRole("button", { name: "RequestedPath", exact: true })
  ).toBeVisible();
  await page.getByRole("button", { name: "Main Menu" }).click();
  await page.getByText("Document Settings", { exact: true }).click();
  await page.getByRole("tab", { name: "Code Generation" }).click();
  await page
    .getByRole("button", { name: "Choose Folder for Generated Files" })
    .click();
  await expect(
    page.getByRole("textbox", { name: "Output root relative to project" })
  ).toHaveValue("src\\main\\java\\frc\\robot");
  await page.getByRole("checkbox", { name: "Generate variables" }).uncheck();
  await page.getByRole("button", { name: "Close settings" }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file)).generatedJavaFile("ChoreoTraj.java"),
        fixture
      )
    )
    .toContain("package frc.robot;");
});

test("playback wraps instead of stopping at the end", async ({ page }) => {
  await mount(page);
  await addWaypoints(page, 2);
  await page.getByRole("button", { name: "Generate", exact: true }).click();
  await expect(
    page.getByRole("button", { name: "Play Path Animation" })
  ).toBeVisible();
  await page.getByRole("button", { name: "Play Path Animation" }).click();
  await page.waitForTimeout(1400);
  await expect(
    page.getByRole("button", { name: "Pause Path Animation" })
  ).toBeVisible();
  const time = Number(
    await page
      .getByRole("slider", { name: "Path animation time" })
      .getAttribute("aria-valuenow")
  );
  expect(time).toBeGreaterThanOrEqual(0);
  expect(time).toBeLessThan(1);
});

test("draws the legacy robot above editing overlays and flips it separately", async ({
  page
}) => {
  await mount(page);
  const field = await addWaypoints(page, 2);
  await page.getByRole("button", { name: "Generate", exact: true }).click();
  const robot = field.locator("#robot-preview");
  await expect(robot).toBeVisible();
  await expect(robot).toHaveAttribute("pointer-events", "none");
  const outline = robot.locator(':scope > use[href="#robot-preview-bumpers"]');
  await expect(outline).toHaveAttribute("stroke", "white");
  await expect(outline).toHaveAttribute(
    "clip-path",
    "url(#robot-preview-clip)"
  );
  await expect(outline).toHaveAttribute("vector-effect", "non-scaling-stroke");
  await expect
    .poll(async () => Number(await outline.getAttribute("stroke-width")))
    .toBeGreaterThan(0);
  await expect(robot.locator('polygon[fill="white"]')).toHaveAttribute(
    "transform",
    "translate(1 0)"
  );
  await expect(robot.locator('circle[fill="white"]')).toHaveCount(4);
  await expect(robot.locator('circle[cx="1"][cy="-1"]')).toHaveAttribute(
    "r",
    "0.05"
  );
  await page
    .getByRole("group", { name: "Constraint tools" })
    .getByRole("button", { name: "Max Linear Velocity" })
    .click();
  const placement = field
    .locator('[data-geometry-overlay="placement"]')
    .first();
  await expect(placement).toBeVisible();
  expect(
    await robot.evaluate((element) =>
      Boolean(
        element.compareDocumentPosition(
          document.querySelector('[data-geometry-overlay="placement"]')!
        ) & Node.DOCUMENT_POSITION_PRECEDING
      )
    )
  ).toBe(true);
  await field
    .getByRole("button", { name: "Place constraint on segment 1-2" })
    .click();
  await expect(
    page.getByRole("textbox", { name: "Max Velocity" })
  ).toBeVisible();
  await page.getByRole("button", { name: "View layers" }).click();
  const layers = page.getByRole("group", { name: "View layers" });
  await layers.getByRole("button", { name: "Flipped trajectory" }).click();
  const flippedRobot = field.locator('use[href="#robot-preview"]');
  await expect(flippedRobot).toHaveAttribute("transform", "rotate(180)");
  await expect(flippedRobot).toHaveAttribute("pointer-events", "none");
  expect(
    await flippedRobot.evaluate((element) => element.previousElementSibling?.id)
  ).toBe("robot-preview");
  await layers.getByRole("button", { name: "Trajectory", exact: true }).click();
  await expect(robot).toHaveCount(0);
});
