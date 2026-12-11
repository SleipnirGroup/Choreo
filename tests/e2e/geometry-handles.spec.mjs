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

test("handles brighten on hover and focus without opaque backgrounds", async ({
  page
}) => {
  const control = handle(page, "Geometry position");
  const icon = page.locator('[data-geometry-handle-icon="Geometry position"]');
  const background = page.locator(
    '[data-handle-background="Geometry position"]'
  );
  await expect(control).toHaveAttribute("fill", "transparent");
  await expect(icon).toBeVisible();
  await expect(icon.locator("path")).toHaveCount(1);
  const idleFill = Number(await background.getAttribute("fill-opacity"));
  const idleIcon = Number(await icon.getAttribute("opacity"));
  expect(idleFill).toBeGreaterThan(0);
  expect(idleFill).toBeLessThan(1);
  expect(idleIcon).toBeGreaterThan(0);
  expect(idleIcon).toBeLessThan(1);
  await control.hover();
  const activeFill = Number(await background.getAttribute("fill-opacity"));
  expect(activeFill).toBeGreaterThan(idleFill);
  expect(activeFill).toBeLessThan(1);
  expect(Number(await icon.getAttribute("opacity"))).toBeGreaterThan(idleIcon);
  await page.mouse.move(0, 0);
  await expect(background).toHaveAttribute("fill-opacity", String(idleFill));
  await expect(icon).toHaveAttribute("opacity", String(idleIcon));
  await control.focus();
  await expect(icon).toBeVisible();
  await expect(background).toHaveAttribute("fill-opacity", String(activeFill));
  await expect(
    page.locator('[data-geometry-handle-focus="Geometry position"]')
  ).toBeVisible();
  await control.evaluate((element) => element.blur());
  await expect(background).toHaveAttribute("fill-opacity", String(idleFill));
});

test("free translation shows arrows along both editable axes", async ({
  page
}) => {
  await page.evaluate(() => window.geometryTest.setGeometry("polygon"));
  const control = handle(page, "Vertex 1");
  const icon = page.locator('[data-geometry-handle-icon="Vertex 1"]');
  await expect(control).toHaveAttribute("data-degrees-of-freedom", "xy");
  await expect(icon.locator("path")).toHaveCount(2);
  await expect(icon.locator("path").nth(1)).toHaveAttribute(
    "transform",
    "rotate(90)"
  );
});

for (const scenario of [
  {
    geometry: "rectangle",
    label: "Geometry position",
    guide: "translation-snap",
    lines: 2
  },
  {
    geometry: "rotation",
    label: "Geometry heading",
    guide: "rotation-snap",
    lines: 72
  }
]) {
  test(`Shift-hover shows ${scenario.guide} guides`, async ({ page }) => {
    await page.evaluate(
      (name) => window.geometryTest.setGeometry(name),
      scenario.geometry
    );
    const control = handle(page, scenario.label);
    const guide = page.locator(`[data-geometry-guide="${scenario.guide}"]`);
    await control.hover();
    await expect(guide).toHaveCount(0);
    await page.keyboard.down("Shift");
    await expect(guide.locator("line")).toHaveCount(scenario.lines);
    await expect(guide).toHaveAttribute("pointer-events", "none");
    await page.keyboard.up("Shift");
    await expect(guide).toHaveCount(0);
    await page.mouse.move(0, 0);
    await page.keyboard.down("Shift");
    await control.hover();
    await expect(guide.locator("line")).toHaveCount(scenario.lines);
    await page.mouse.move(0, 0);
    await expect(guide).toHaveCount(0);
    await page.keyboard.up("Shift");
  });
}

test("translation guides fade along both axes and stay at the drag origin", async ({
  page
}) => {
  await page.evaluate(() => {
    window.geometryTest.setGeometry("rectangle");
    window.geometryTest.behavior = "hold";
  });
  const control = handle(page, "Geometry position");
  await control.hover();
  await page.keyboard.down("Shift");
  const guide = page.locator('[data-geometry-guide="translation-snap"]');
  await expect(guide.locator("line")).toHaveCount(2);
  const lines = guide.locator("line");
  await expect(lines.nth(0)).toHaveAttribute("y1", "2");
  await expect(lines.nth(0)).toHaveAttribute("y2", "2");
  await expect(lines.nth(1)).toHaveAttribute("x1", "1");
  await expect(lines.nth(1)).toHaveAttribute("x2", "1");
  for (const gradient of await guide.locator("linearGradient").all()) {
    await expect(gradient).toHaveAttribute("gradientUnits", "userSpaceOnUse");
    await expect(gradient.locator("stop").nth(0)).toHaveAttribute(
      "stop-opacity",
      "0"
    );
    await expect(gradient.locator("stop").nth(1)).toHaveAttribute(
      "stop-opacity",
      "0.7"
    );
    await expect(gradient.locator("stop").nth(2)).toHaveAttribute(
      "stop-opacity",
      "0"
    );
  }
  const box = await control.boundingBox();
  await page.mouse.down();
  await page.mouse.move(
    box.x + box.width / 2 + 60,
    box.y + box.height / 2 + 20
  );
  await expect(control).toHaveAttribute("cx", "1.6");
  await expect(lines.nth(1)).toHaveAttribute("x1", "1");
  await page.keyboard.up("Shift");
  await expect(guide).toHaveCount(0);
  await page.keyboard.down("Shift");
  await expect(guide.locator("line")).toHaveCount(2);
  await page.mouse.up();
  await page.keyboard.up("Shift");
  await expect.poll(() => commits(page)).toHaveLength(1);
  await page.evaluate(() => window.geometryTest.release());
});

test("Shift-hover does not show guides for locked, single-axis, or size handles", async ({
  page
}) => {
  await page.keyboard.down("Shift");
  await handle(page, "Geometry position").hover();
  await expect(page.locator('[data-geometry-guide$="-snap"]')).toHaveCount(0);
  await page.evaluate(() => window.geometryTest.setGeometry("rectangle"));
  await handle(page, "Geometry x size").hover();
  await expect(page.locator('[data-geometry-guide$="-snap"]')).toHaveCount(0);
  await page.evaluate(() => window.geometryTest.setEditable(false));
  await handle(page, "Geometry heading").hover();
  await expect(page.locator('[data-geometry-guide$="-snap"]')).toHaveCount(0);
  await page.keyboard.up("Shift");
});

for (const scenario of [
  {
    name: "rectangle position",
    geometry: "rectangle",
    label: "Geometry position",
    delta: { x: 0.6, y: 0.2 },
    expected: [{ id: "center.x", value: 1.6 }]
  },
  {
    name: "position in a rotated frame",
    geometry: "rectangle",
    label: "Geometry position",
    frameTransform: "rotate(90 1 2)",
    delta: { x: 0.6, y: 0.2 },
    expected: [{ id: "center.x", value: 1.6 }]
  },
  {
    name: "polygon vertex",
    geometry: "polygon",
    label: "Vertex 1",
    delta: { x: 0.2, y: 0.6 },
    expected: [{ id: "vertex.0.y", value: 1.6 }]
  },
  {
    name: "polygon position",
    geometry: "polygon",
    label: "Polygon position",
    delta: { x: -0.6, y: 0.2 },
    expected: [
      { id: "vertex.0.x", value: 0.4 },
      { id: "vertex.1.x", value: 2.4 },
      { id: "vertex.2.x", value: 1.4 }
    ]
  },
  {
    name: "single-axis position",
    geometry: "position",
    label: "Geometry position",
    delta: { x: 0.2, y: 0.6 },
    expected: [{ id: "x", value: 1.2 }]
  }
]) {
  test(`Shift constrains ${scenario.name} drag`, async ({ page }) => {
    await page.evaluate((name) => {
      window.geometryTest.setGeometry(name);
      window.geometryTest.behavior = "hold";
    }, scenario.geometry);
    const points = await handle(page, scenario.label).evaluate(
      (element, { delta, frameTransform }) => {
        if (frameTransform) {
          element.ownerSVGElement
            .querySelector(":scope > g")
            .setAttribute("transform", frameTransform);
        }
        const matrix = element.getScreenCTM();
        const x = Number(element.getAttribute("cx"));
        const y = Number(element.getAttribute("cy"));
        const start = new DOMPoint(x, y).matrixTransform(matrix);
        const end = new DOMPoint(x + delta.x, y + delta.y).matrixTransform(
          matrix
        );
        return {
          start: { x: start.x, y: start.y },
          end: { x: end.x, y: end.y }
        };
      },
      scenario
    );
    await page.mouse.move(points.start.x, points.start.y);
    await page.keyboard.down("Shift");
    await page.mouse.down();
    await page.mouse.move(points.end.x, points.end.y);
    await page.mouse.up();
    await page.keyboard.up("Shift");
    await expect.poll(() => commits(page)).toHaveLength(1);
    expect((await commits(page))[0].edits).toEqual(scenario.expected);
    await page.evaluate(() => window.geometryTest.release());
  });
}

test("Shift toggles and changes the dominant axis during a position drag", async ({
  page
}) => {
  await page.evaluate(() => {
    window.geometryTest.setGeometry("rectangle");
    window.geometryTest.behavior = "hold";
  });
  const control = handle(page, "Geometry position");
  const points = await control.evaluate((element) => {
    const matrix = element.getScreenCTM();
    const point = (x, y) => {
      const result = new DOMPoint(x, y).matrixTransform(matrix);
      return { x: result.x, y: result.y };
    };
    return { start: point(1, 2), x: point(1.6, 2.2), y: point(1.2, 2.6) };
  });
  await page.mouse.move(points.start.x, points.start.y);
  await page.mouse.down();
  await page.mouse.move(points.x.x, points.x.y);
  await expect(control).toHaveAttribute("cx", "1.6");
  await expect(control).toHaveAttribute("cy", "2.2");
  await page.keyboard.down("Shift");
  await expect(control).toHaveAttribute("cy", "2");
  await page.mouse.move(points.y.x, points.y.y);
  await expect(control).toHaveAttribute("cx", "1");
  await expect(control).toHaveAttribute("cy", "2.6");
  await page.keyboard.up("Shift");
  await expect(control).toHaveAttribute("cx", "1.2");
  await page.keyboard.down("Shift");
  await expect(control).toHaveAttribute("cx", "1");
  await page.mouse.up();
  await page.keyboard.up("Shift");
  await expect.poll(() => commits(page)).toHaveLength(1);
  expect((await commits(page))[0].edits).toEqual([
    { id: "center.y", value: 2.6 }
  ]);
  await page.evaluate(() => window.geometryTest.release());
});

test("the transparent area outside an arrow still starts a drag", async ({
  page
}) => {
  const control = handle(page, "Geometry position");
  const points = await control.evaluate((element) => {
    const matrix = element.getScreenCTM();
    const x = Number(element.getAttribute("cx"));
    const y = Number(element.getAttribute("cy"));
    const radius = Number(element.getAttribute("r"));
    const start = new DOMPoint(x + radius * 0.8, y).matrixTransform(matrix);
    const end = new DOMPoint(x + radius * 0.8 + 0.2, y).matrixTransform(matrix);
    return { start, end };
  });
  await page.mouse.move(points.start.x, points.start.y);
  await page.mouse.down();
  await page.mouse.move(points.end.x, points.end.y);
  const background = page.locator(
    '[data-handle-background="Geometry position"]'
  );
  const duringDrag = Number(await background.getAttribute("fill-opacity"));
  expect(duringDrag).toBeGreaterThan(0);
  expect(duringDrag).toBeLessThan(1);
  await page.mouse.up();
  await expect.poll(() => commits(page)).toHaveLength(1);
  expect((await commits(page))[0].edits).toEqual([{ id: "x", value: 1.2 }]);
});

test("locked handles show a gray lock", async ({ page }) => {
  await page.evaluate(() => window.geometryTest.setEditable(false));
  const control = handle(page, "Geometry position");
  const icon = page.locator('[data-geometry-handle-icon="Geometry position"]');
  await expect(control).toHaveAttribute("aria-disabled", "true");
  await expect(icon).toHaveAttribute("stroke", "#777");
  await expect(icon.locator("path")).toHaveCount(2);
});

for (const { geometry, label, center } of [
  { geometry: "rotation", label: "Geometry heading", center: null },
  {
    geometry: "rectangle",
    label: "Geometry heading",
    center: "Geometry position"
  },
  { geometry: "polygon", label: "Polygon rotation", center: "Polygon position" }
]) {
  test(`${geometry} rotation arrow points away from its center`, async ({
    page
  }) => {
    await page.evaluate(
      (name) => window.geometryTest.setGeometry(name),
      geometry
    );
    const control = handle(page, label);
    const icon = page.locator(`[data-geometry-handle-icon="${label}"]`);
    await expect(icon.locator("[data-rotation-arrow]")).toBeVisible();
    await expect(icon.locator("[data-rotation-arc]")).toBeVisible();
    const alignmentError = () =>
      page.evaluate(
        ({ label, center }) => {
          const target = document.querySelector(
            `[data-geometry-handle="${label}"]`
          );
          const origin = center
            ? document.querySelector(`[data-geometry-handle="${center}"]`)
            : null;
          const x =
            Number(target.getAttribute("cx")) -
            (origin ? Number(origin.getAttribute("cx")) : 0);
          const y =
            Number(target.getAttribute("cy")) -
            (origin ? Number(origin.getAttribute("cy")) : 0);
          const matrix = document
            .querySelector(`[data-geometry-handle-icon="${label}"]`)
            .transform.baseVal.consolidate().matrix;
          const length = Math.hypot(x, y);
          return Math.hypot(matrix.a - x / length, matrix.b - y / length);
        },
        { label, center }
      );
    expect(await alignmentError()).toBeLessThan(0.000001);
    const box = await control.boundingBox();
    expect(box).not.toBeNull();
    await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
    await page.mouse.down();
    await page.mouse.move(
      box.x + box.width / 2 + 20,
      box.y + box.height / 2 - 20
    );
    await expect.poll(alignmentError).toBeLessThan(0.000001);
    await page.mouse.up();
  });
}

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
    expected: [
      { id: "heading", value: (7.074 * Math.PI) / 180, format: "degrees" }
    ]
  },
  {
    name: "negative heading",
    geometry: "rotation",
    handle: "Geometry heading",
    origin: { x: 0, y: 0 },
    angle: -0.123456,
    expected: [
      { id: "heading", value: (-7.074 * Math.PI) / 180, format: "degrees" }
    ]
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
  test(`${scenario.name} drag commits values at handle precision`, async ({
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
  expect((await commits(page))[0].edits[0].value).toBe(Math.PI / 36);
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
