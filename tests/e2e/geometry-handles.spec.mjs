import { expect, test as base } from "@playwright/test";
import { createServer } from "vite";
import { fileURLToPath } from "node:url";

const test = base.extend({
  fixtureUrl: async ({}, use, testInfo) => {
    const vite = await createServer({
      configFile: false,
      root: fileURLToPath(new URL("./fixtures", import.meta.url)),
      cacheDir: testInfo.outputPath("vite-cache"),
      esbuild: { jsx: "automatic" },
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
      server: { host: "127.0.0.1", port: 0 }
    });
    await vite.listen();
    try {
      await use(`http://127.0.0.1:${vite.httpServer.address().port}`);
    } finally {
      await vite.close();
    }
  }
});

test.beforeEach(async ({ page, fixtureUrl }) => {
  await page.route(`${fixtureUrl}/geometry-fixture`, async (route) => {
    await route.fulfill({
      contentType: "text/html",
      body: '<div id="root"></div><script type="module" src="/geometry-handles.jsx"></script>'
    });
  });
  await page.goto(`${fixtureUrl}/geometry-fixture`);
  await expect(
    page.locator('[data-geometry-handle="Geometry position"]')
  ).toBeVisible();
});

const handle = (page, name) => page.locator(`[data-geometry-handle="${name}"]`);
const commits = (page) => page.evaluate(() => window.geometryTest.commits);

for (const scenario of [
  {
    name: "position",
    geometry: "position",
    handle: "Geometry position",
    delta: { x: 0.123456, y: 0 },
    expected: [{ id: "x", value: 1.1235 }]
  },
  {
    name: "heading",
    geometry: "rotation",
    handle: "Geometry heading",
    origin: { x: 0, y: 0 },
    angle: 0.123456,
    expected: [{ id: "heading", value: 0.1235 }]
  },
  {
    name: "negative heading",
    geometry: "rotation",
    handle: "Geometry heading",
    origin: { x: 0, y: 0 },
    angle: -0.123456,
    expected: [{ id: "heading", value: -0.1235 }]
  },
  {
    name: "polygon rotation",
    geometry: "polygon",
    handle: "Polygon rotation",
    origin: { x: 2, y: 5 / 3 },
    angle: 0.123456,
    expected: [
      { id: "vertex.0.x", value: 1.0897 },
      { id: "vertex.0.y", value: 0.8819 },
      { id: "vertex.1.x", value: 3.0745 },
      { id: "vertex.1.y", value: 1.1282 },
      { id: "vertex.2.x", value: 1.8358 },
      { id: "vertex.2.y", value: 2.9899 }
    ]
  },
  {
    name: "rotated rectangle size",
    geometry: "rectangle",
    handle: "Geometry x size",
    delta: { x: 0, y: 0.123456 },
    expected: [{ id: "size.x", value: 2.2469 }]
  },
  {
    name: "circle radius",
    geometry: "circle",
    handle: "Geometry radius",
    delta: { x: 0.123456, y: 0 },
    expected: [{ id: "radius", value: 0.1735 }]
  },
  {
    name: "polygon translation",
    geometry: "polygon",
    handle: "Polygon position",
    delta: { x: -0.123456, y: 0 },
    expected: [
      { id: "vertex.0.x", value: 0.8765 },
      { id: "vertex.1.x", value: 2.8765 },
      { id: "vertex.2.x", value: 1.8765 }
    ]
  }
]) {
  test(`${scenario.name} drag commits values rounded to 0.0001 SI units`, async ({
    page
  }) => {
    await page.evaluate((name) => {
      window.geometryTest.setGeometry(name);
      window.geometryTest.behavior = "hold";
    }, scenario.geometry);
    const control = handle(page, scenario.handle);
    const points = await control.evaluate((element, config) => {
      const matrix = element.getScreenCTM();
      const x = Number(element.getAttribute("cx"));
      const y = Number(element.getAttribute("cy"));
      let endX;
      let endY;
      if (config.origin) {
        const dx = x - config.origin.x;
        const dy = y - config.origin.y;
        endX =
          config.origin.x +
          dx * Math.cos(config.angle) -
          dy * Math.sin(config.angle);
        endY =
          config.origin.y +
          dx * Math.sin(config.angle) +
          dy * Math.cos(config.angle);
      } else {
        endX = x + config.delta.x;
        endY = y + config.delta.y;
      }
      const start = new DOMPoint(x, y).matrixTransform(matrix);
      const end = new DOMPoint(endX, endY).matrixTransform(matrix);
      return { start: { x: start.x, y: start.y }, end: { x: end.x, y: end.y } };
    }, scenario);
    await page.mouse.move(points.start.x, points.start.y);
    await page.mouse.down();
    await page.mouse.move(points.end.x, points.end.y);
    expect(await commits(page)).toEqual([]);
    if (scenario.geometry === "position") {
      await expect(control).toHaveAttribute(
        "cx",
        String(scenario.expected[0].value)
      );
    }
    await page.mouse.up();
    await expect.poll(() => commits(page)).toHaveLength(1);
    expect((await commits(page))[0].edits).toEqual(scenario.expected);
    await page.evaluate(() => window.geometryTest.release());
  });
}

test("sub-resolution handle movement does not commit unchanged values", async ({
  page
}) => {
  const control = handle(page, "Geometry position");
  const bounds = await control.boundingBox();
  const start = {
    x: bounds.x + bounds.width / 2,
    y: bounds.y + bounds.height / 2
  };
  await page.mouse.move(start.x, start.y);
  await page.mouse.down();
  await page.mouse.move(start.x + 0.001, start.y);
  await expect(control).toHaveAttribute("cx", "1");
  await page.mouse.up();
  expect(await commits(page)).toEqual([]);
});

test("disabling editing cancels an active drag and its preview", async ({
  page
}) => {
  const position = handle(page, "Geometry position");
  const box = await position.boundingBox();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2 + 40, box.y + box.height / 2);
  await expect(position).not.toHaveAttribute("cx", "1");
  await page.evaluate(() => window.geometryTest.setEditable(false));
  await expect(position).toHaveAttribute("cx", "1");
  await page.mouse.up();
  await page.evaluate(() => window.geometryTest.setEditable(true));
  await expect(position).toHaveAttribute("aria-disabled", "false");
  expect(await commits(page)).toEqual([]);
});

test("a released drag retains its preview while the host saves", async ({
  page
}) => {
  await page.evaluate(() => {
    window.geometryTest.behavior = "hold";
  });
  const position = handle(page, "Geometry position");
  const box = await position.boundingBox();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2 + 40, box.y + box.height / 2);
  const preview = await position.getAttribute("cx");
  await page.mouse.up();
  await expect.poll(() => commits(page)).toHaveLength(1);
  await page.evaluate(() => window.geometryTest.setEditable(false));
  await expect(position).toHaveAttribute("cx", preview);
  await expect(position).toHaveAttribute("data-degrees-of-freedom", "x");
  await expect(position).toHaveAttribute("aria-disabled", "true");
  await page.evaluate(() => window.geometryTest.release());
  await expect(position).toHaveAttribute("cx", "1");
});

test("re-enabling editing does not revive a cancelled drag", async ({
  page
}) => {
  const position = handle(page, "Geometry position");
  const box = await position.boundingBox();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2 + 40, box.y + box.height / 2);
  await expect(position).not.toHaveAttribute("cx", "1");
  await page.evaluate(() => window.geometryTest.setEditable(false));
  await expect(position).toHaveAttribute("aria-disabled", "true");
  await page.evaluate(() => window.geometryTest.setEditable(true));
  await expect(position).toHaveAttribute("aria-disabled", "false");
  await page.mouse.move(box.x + box.width / 2 + 60, box.y + box.height / 2);
  await page.mouse.up();
  await expect(position).toHaveAttribute("cx", "1");
  expect(await commits(page)).toEqual([]);
});

test("keyboard position editing respects locked axes and modifiers", async ({
  page
}) => {
  const position = handle(page, "Geometry position");
  await page.keyboard.press("Tab");
  await expect(position).toBeFocused();
  await expect(
    page.locator('[data-geometry-handle-focus="Geometry position"]')
  ).toBeVisible();
  await position.press("ArrowUp");
  expect(await commits(page)).toEqual([]);
  await position.press("Shift+ArrowRight");
  await expect.poll(() => commits(page)).toHaveLength(1);
  expect((await commits(page))[0]).toEqual({
    handleId: "position",
    edits: [{ id: "x", value: 2 }]
  });
  await position.press("Alt+ArrowLeft");
  await expect.poll(() => commits(page)).toHaveLength(2);
  expect((await commits(page))[1].edits[0].value).toBeCloseTo(0.99);
});

test("locked handles are not tabbable and cannot be nudged", async ({
  page
}) => {
  await page.evaluate(() => window.geometryTest.setEditable(false));
  const position = handle(page, "Geometry position");
  await expect(position).toHaveAttribute("tabindex", "-1");
  await expect(position).toHaveAttribute("aria-disabled", "true");
  await position.focus();
  await position.press("ArrowRight");
  expect(await commits(page)).toEqual([]);
});

test("keyboard rotation uses angular steps", async ({ page }) => {
  await page.evaluate(() => window.geometryTest.setGeometry("rotation"));
  const heading = handle(page, "Geometry heading");
  await heading.focus();
  await heading.press("ArrowRight");
  await expect.poll(() => commits(page)).toHaveLength(1);
  expect((await commits(page))[0].edits[0].value).toBe(0.0873);
});

for (const geometry of ["regularInscribed", "regularCircumscribed"]) {
  test(`${geometry} radius handle edits only the defining circle`, async ({
    page
  }) => {
    await page.evaluate((name) => {
      window.geometryTest.setGeometry(name);
      window.geometryTest.behavior = "hold";
    }, geometry);
    const radius = handle(page, "Geometry radius");
    await radius.focus();
    await radius.press("ArrowRight");
    await expect.poll(() => commits(page)).toHaveLength(1);
    expect((await commits(page))[0].edits).toEqual([
      { id: "radius", value: 1.1 }
    ]);
    await expect(page.locator("[data-regular-polygon-circle]")).toHaveAttribute(
      "r",
      "1.1"
    );
    await expect(page.locator("[data-regular-polygon-radius]")).toHaveAttribute(
      "x2",
      "1.1"
    );
    const points = (
      await page
        .locator("[data-regular-polygon-outline]")
        .getAttribute("points")
    )
      .split(" ")
      .map((point) => point.split(",").map(Number));
    expect(points).toHaveLength(4);
    const expectedRadius =
      geometry === "regularInscribed" ? 1.1 / Math.cos(Math.PI / 4) : 1.1;
    for (const point of points) {
      expect(Math.hypot(...point)).toBeCloseTo(expectedRadius);
    }
    await expect(page.locator('[data-geometry-handle^="Vertex "]')).toHaveCount(
      0
    );
    await page.evaluate(() => window.geometryTest.release());
  });
}

test("regular polygon heading edits the center pose rather than vertex coordinates", async ({
  page
}) => {
  await page.evaluate(() =>
    window.geometryTest.setGeometry("regularInscribed")
  );
  const heading = handle(page, "Geometry heading");
  await heading.focus();
  await heading.press("ArrowRight");
  await expect.poll(() => commits(page)).toHaveLength(1);
  expect((await commits(page))[0].edits).toHaveLength(1);
  expect((await commits(page))[0].edits[0].id).toBe("center.heading");
  expect((await commits(page))[0].edits[0].value).toBeCloseTo(
    Math.PI / 2 + Math.PI / 36
  );
});

test("keyboard sizing follows the rotated local axis and rectangle scaling", async ({
  page
}) => {
  await page.evaluate(() => window.geometryTest.setGeometry("rectangle"));
  const size = handle(page, "Geometry x size");
  await size.focus();
  await size.press("ArrowUp");
  await expect.poll(() => commits(page)).toHaveLength(1);
  const edit = (await commits(page))[0].edits[0];
  expect(edit.id).toBe("size.x");
  expect(edit.value).toBeCloseTo(2.2);
});

test("keyboard radius shrinking respects the ellipse minimum", async ({
  page
}) => {
  await page.evaluate(() => window.geometryTest.setGeometry("circle"));
  const radius = handle(page, "Geometry radius");
  await radius.focus();
  await radius.press("ArrowLeft");
  await expect.poll(() => commits(page)).toHaveLength(1);
  expect((await commits(page))[0].edits).toEqual([
    { id: "radius", value: 0.001 }
  ]);
});

test("keyboard polygon translation commits indexed component IDs", async ({
  page
}) => {
  await page.evaluate(() => window.geometryTest.setGeometry("polygon"));
  const position = handle(page, "Polygon position");
  await position.focus();
  await position.press("ArrowRight");
  await expect.poll(() => commits(page)).toHaveLength(1);
  expect((await commits(page))[0].edits.map((edit) => edit.id)).toEqual([
    "vertex.0.x",
    "vertex.1.x",
    "vertex.2.x"
  ]);
});

test("keyboard commits report failures and allow a subsequent edit", async ({
  page
}) => {
  await page.evaluate(() => {
    window.geometryTest.behavior = "reject";
  });
  const position = handle(page, "Geometry position");
  await position.focus();
  await position.press("ArrowRight");
  await expect
    .poll(() => page.evaluate(() => window.geometryTest.errors))
    .toEqual(["commit failed"]);
  await expect(position).toHaveAttribute("cx", "1");
  await position.press("ArrowLeft");
  await expect.poll(() => commits(page)).toHaveLength(2);
});

test("pending keyboard commits block further edits and keep the original snapshot", async ({
  page
}) => {
  await page.evaluate(() => {
    window.geometryTest.behavior = "hold";
  });
  const position = handle(page, "Geometry position");
  await position.focus();
  await position.press("ArrowRight");
  await expect.poll(() => commits(page)).toHaveLength(1);
  await position.press("ArrowRight");
  expect(await commits(page)).toHaveLength(1);
  await page.evaluate(() => window.geometryTest.setGeometry("rotation"));
  expect((await commits(page))[0].handleId).toBe("position");
  await page.evaluate(() => window.geometryTest.release());
});
