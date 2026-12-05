import { expect, test as base } from "@playwright/test";
import { createServer } from "vite";
import { fileURLToPath } from "node:url";
import { startExpressionWebSocketServer } from "../../expression-service-websocket/src/index.mjs";

const test = base.extend({
  demoUrl: async ({ browserName }, use, testInfo) => {
    expect(browserName).toBe("chromium");
    const executable = process.env.EXPRESSION_SERVICE_BIN;
    test.skip(
      !executable,
      "Set EXPRESSION_SERVICE_BIN to the standalone native server"
    );
    const vite = await createServer({
      configFile: false,
      root: fileURLToPath(new URL("../../expression-ui/demo", import.meta.url)),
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
      server: {
        host: "127.0.0.1",
        port: 0,
        watch: { ignored: ["**/build/**", "**/test-results/**"] }
      }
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
      await use(`${origin}/?service=${encodeURIComponent(service.url)}`);
    } finally {
      await service.close();
      await vite.close();
    }
    expect(errors).toEqual([]);
  }
});

test.beforeEach(async ({ page, demoUrl }) => {
  await page.goto(demoUrl);
  await expect(page.getByText("Connected", { exact: true })).toBeVisible();
  await expect(
    page.locator('[data-geometry-overlay="Rectangle"]')
  ).toBeVisible();
});

async function drag(page, label, dx, dy) {
  const handle = page.locator(`[data-geometry-handle="${label}"]`);
  await handle.scrollIntoViewIfNeeded();
  const box = await handle.boundingBox();
  expect(box).not.toBeNull();
  const x = box.x + box.width / 2;
  const y = box.y + box.height / 2;
  await page.mouse.move(x, y);
  await page.mouse.down();
  await page.mouse.move(x + dx, y + dy, { steps: 4 });
  await page.mouse.up();
}

async function polygonCoordinates(page, count) {
  const coordinates = [];
  for (let index = 0; index < count; index += 1) {
    const point = {};
    for (const axis of ["x", "y"]) {
      const text = await page
        .locator("li")
        .filter({ hasText: `vertex.${index}.${axis}:` })
        .textContent();
      point[axis] = Number.parseFloat(text.split(":")[1]);
    }
    coordinates.push(point);
  }
  return coordinates;
}

test("partially locked positions show only the editable axis", async ({
  page
}) => {
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "x");
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "ew-resize");

  await page.getByLabel("Geometry expression").fill("Translation(width, 2 m)");
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "y");
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "ns-resize");
});

test("unrestricted positions use grab and grabbing cursors", async ({
  page
}) => {
  await page.getByLabel("Example").selectOption("Translation");
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "xy");
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "grab");
  await page.mouse.down();
  await expect(handle).toHaveCSS("cursor", "grabbing");
  await page.mouse.up();
  await expect(handle).toHaveCSS("cursor", "grab");
});

test("translation guide follows the position handle during a drag", async ({
  page
}) => {
  await page.getByLabel("Example").selectOption("Translation");
  const guide = page.locator('[data-geometry-guide="translation"]');
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(guide).toHaveAttribute("x1", "0");
  await expect(guide).toHaveAttribute("y1", "0");
  await expect(guide).toHaveAttribute("x2", await handle.getAttribute("cx"));
  await expect(guide).toHaveAttribute("y2", await handle.getAttribute("cy"));
  await expect(guide).toHaveCSS("pointer-events", "none");
  await handle.scrollIntoViewIfNeeded();
  const box = await handle.boundingBox();
  expect(box).not.toBeNull();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2 + 40, box.y + box.height / 2);
  await expect(guide).not.toHaveAttribute("x2", "3");
  await expect(guide).toHaveAttribute("x2", await handle.getAttribute("cx"));
  await page.mouse.up();
});

test("rotation guide connects the origin and positive-x reference to the handle", async ({
  page
}) => {
  await page.getByLabel("Example").selectOption("Rotation");
  const guide = page.locator('[data-geometry-guide="rotation"]');
  const reference = page.locator('[data-geometry-guide="rotation-reference"]');
  const handle = page.locator('[data-geometry-handle="Geometry heading"]');
  await expect(
    page.locator('[data-geometry-handle="Geometry position"]')
  ).toHaveCount(0);
  await expect(guide).toHaveAttribute("x1", "0");
  await expect(guide).toHaveAttribute("y1", "0");
  await expect(guide).toHaveAttribute("x2", await handle.getAttribute("cx"));
  await expect(guide).toHaveAttribute("y2", await handle.getAttribute("cy"));
  await expect(reference).toHaveAttribute("y2", "0");
  expect(Number(await reference.getAttribute("x2"))).toBeGreaterThan(0);
  await expect(guide).toHaveCSS("pointer-events", "none");
  await drag(page, "Geometry heading", 20, -40);
  await expect(guide).toHaveAttribute("x2", await handle.getAttribute("cx"));
  await expect(guide).toHaveAttribute("y2", await handle.getAttribute("cy"));
});

for (const [label, angle, insideY, outsideY] of [
  ["positive", 90, 0.2, -0.2],
  ["negative", -90, -0.2, 0.2],
  ["normalized", 270, -0.2, 0.2]
]) {
  test(`rotation sector shows the ${label} sweep`, async ({ page }) => {
    await page.getByLabel("Geometry expression").fill(`Rotation(${angle} deg)`);
    const sector = page.locator('[data-geometry-guide="rotation-sector"]');
    await expect(sector).toHaveCount(1);
    await expect(sector).toHaveCSS("pointer-events", "none");
    const contains = (y) =>
      sector.evaluate(
        (path, pointY) => path.isPointInFill({ x: 0.2, y: pointY }),
        y
      );
    await expect.poll(() => contains(insideY)).toBe(true);
    expect(await contains(outsideY)).toBe(false);
  });
}

test("zero rotation has no filled sector", async ({ page }) => {
  await page.getByLabel("Geometry expression").fill("Rotation(0 deg)");
  const sector = page.locator('[data-geometry-guide="rotation-sector"]');
  await expect(sector).toHaveCount(1);
  expect(
    await sector.evaluate((path) => path.isPointInFill({ x: 0.2, y: 0.1 }))
  ).toBe(false);
});

test("transform guides connect the origin, position, and heading handles", async ({
  page
}) => {
  await page.getByLabel("Example").selectOption("Transform");
  const position = page.locator('[data-geometry-handle="Geometry position"]');
  const heading = page.locator('[data-geometry-handle="Geometry heading"]');
  const translation = page.locator('[data-geometry-guide="translation"]');
  const rotation = page.locator('[data-geometry-guide="rotation"]');
  const reference = page.locator('[data-geometry-guide="rotation-reference"]');
  await expect(translation).toHaveAttribute("x1", "0");
  await expect(translation).toHaveAttribute("y1", "0");
  for (const axis of ["x", "y"]) {
    const positionValue = await position.getAttribute(`c${axis}`);
    await expect(translation).toHaveAttribute(`${axis}2`, positionValue);
    await expect(rotation).toHaveAttribute(`${axis}1`, positionValue);
    await expect(reference).toHaveAttribute(`${axis}1`, positionValue);
    await expect(rotation).toHaveAttribute(
      `${axis}2`,
      await heading.getAttribute(`c${axis}`)
    );
  }
  const sector = page.locator('[data-geometry-guide="rotation-sector"]');
  await expect(sector).toHaveCount(1);
  expect(
    await sector.evaluate((path) => path.isPointInFill({ x: 3.2, y: 2.1 }))
  ).toBe(true);
  expect(
    await sector.evaluate((path) => path.isPointInFill({ x: 3.2, y: 1.9 }))
  ).toBe(false);
});

test("transform rotation sector updates during drag preview", async ({
  page
}) => {
  await page.getByLabel("Example").selectOption("Transform");
  const expression = page.getByLabel("Geometry expression");
  const original = await expression.inputValue();
  const sector = page.locator('[data-geometry-guide="rotation-sector"]');
  const initialPath = await sector.getAttribute("d");
  const handle = page.locator('[data-geometry-handle="Geometry heading"]');
  await handle.scrollIntoViewIfNeeded();
  const box = await handle.boundingBox();
  expect(box).not.toBeNull();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2 - 30);
  await expect(sector).not.toHaveAttribute("d", initialPath);
  await expect(expression).toHaveValue(original);
  await page.mouse.up();
  await expect(expression).not.toHaveValue(original);
});

test("rotated size handles use grab cursors", async ({ page }) => {
  const x = page.locator('[data-geometry-handle="Geometry x size"]');
  const y = page.locator('[data-geometry-handle="Geometry y size"]');
  await expect(x).toHaveAttribute("data-degrees-of-freedom", "x");
  await expect(y).toHaveAttribute("data-degrees-of-freedom", "y");
  await x.hover();
  await expect(x).toHaveCSS("cursor", "grab");
  await page.mouse.down();
  await expect(x).toHaveCSS("cursor", "grabbing");
  await page.mouse.up();
  await expect(x).toHaveCSS("cursor", "grab");
  await y.hover();
  await expect(y).toHaveCSS("cursor", "grab");
});

test("rotation handles indicate rotation and grabbing", async ({ page }) => {
  const handle = page.locator('[data-geometry-handle="Geometry heading"]');
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "rotation");
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "grab");
  await page.mouse.down();
  await expect(handle).toHaveCSS("cursor", "grabbing");
  await page.mouse.up();
  await expect(handle).toHaveCSS("cursor", "grab");
});

test("diagonal host frame transforms use grab cursors", async ({ page }) => {
  await page.getByLabel("Example").selectOption("Translation");
  await page.getByLabel("Geometry expression").fill("Translation(3 m, width)");
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "x");
  await page.locator("svg > g").evaluate((frame) => {
    frame.setAttribute("transform", "scale(1 -1) rotate(45)");
  });
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "grab");
});

test("almost horizontal movement does not use a directional cursor", async ({
  page
}) => {
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "x");
  await page.locator("svg > g").evaluate((frame) => {
    frame.setAttribute("transform", "scale(1 -1) rotate(5)");
  });
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "grab");
});

test("a quarter-turn frame uses the vertical cursor for horizontal movement", async ({
  page
}) => {
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "x");
  await page.locator("svg > g").evaluate((frame) => {
    frame.setAttribute("transform", "translate(3 0) scale(1 -1) rotate(90)");
  });
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "ns-resize");
});

test("rectangle translation preserves the variable-dependent axis", async ({
  page
}) => {
  const expression = page.getByLabel("Geometry expression");
  await drag(page, "Geometry position", 50, -30);
  await expect(expression).not.toHaveValue(
    "Rectangle(Pose(3 m, width, 30 deg), 3 m, 2 m)"
  );
  await expect(expression).toHaveValue(/width, 30 deg/);
  await expect(
    page.locator('[data-geometry-overlay="Rectangle"]')
  ).toBeVisible();
});

test("rotated rectangle sizing changes its local width only", async ({
  page
}) => {
  const expression = page.getByLabel("Geometry expression");
  await drag(page, "Geometry x size", 60, -35);
  await expect(expression).toHaveValue(/width, 30 deg\), [^(),]+ m, 2 m/);
  await expect(page.getByRole("alert")).toHaveCount(0);
  await page.getByText("Component editability").click();
  const width = await page
    .locator("li")
    .filter({ hasText: "size.x:" })
    .textContent();
  expect(Number(width.match(/size\.x: ([\d.]+)/)[1])).toBeGreaterThan(3);
});

test("changing the expression during a drag cannot apply the old handle", async ({
  page
}) => {
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await handle.scrollIntoViewIfNeeded();
  const box = await handle.boundingBox();
  expect(box).not.toBeNull();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2 + 40, box.y + box.height / 2);
  const expression = page.getByLabel("Geometry expression");
  await expect(expression).toHaveValue(
    "Rectangle(Pose(3 m, width, 30 deg), 3 m, 2 m)"
  );
  const replacement = "Translation(1 m, 2 m)";
  await expression.fill(replacement);
  await page.mouse.up();
  await expect(expression).toHaveValue(replacement);
  await expect(
    page.locator('[data-geometry-overlay="Translation"]')
  ).toBeVisible();
});

test("polygon vertex drag preserves locked coordinates and other vertices", async ({
  page
}) => {
  await page.getByLabel("Example").selectOption("Polygon");
  await expect(page.locator('[data-geometry-overlay="Polygon"]')).toBeVisible();
  await drag(page, "Vertex 2", 40, -40);
  const expression = page.getByLabel("Geometry expression");
  await expect(expression).toHaveValue(/Translation\([^(),]+ m, width\)/);
  await expect(expression).toHaveValue(/Translation\(1 m, 1 m\)/);
  await expect(expression).toHaveValue(/Translation\(3 m, 5 m\)/);
});

for (const [label, offset] of [
  ["variable plus literal", "width + 3 m"],
  ["literal plus variable", "3 m + width"],
  ["variable minus literal", "width - 1 m"],
  ["literal minus variable", "3 m - width"]
]) {
  test(`dragging ${label} adjusts the offset while preserving the variable`, async ({
    page
  }) => {
    const expression = page.getByLabel("Geometry expression");
    const source = `Translation(${offset}, 2 m)`;
    await expression.fill(source);
    const handle = page.locator('[data-geometry-handle="Geometry position"]');
    await expect(handle).toHaveAttribute("data-degrees-of-freedom", "xy");
    await page.getByText("Component editability").click();
    const x = page.locator("li").filter({ hasText: "x:" }).first();
    const before = Number.parseFloat((await x.textContent()).split(":")[1]);
    await drag(page, "Geometry position", 40, 0);
    await expect(expression).not.toHaveValue(source);
    await expect(expression).toHaveValue(/width/);
    const after = Number.parseFloat((await x.textContent()).split(":")[1]);
    expect(after).toBeGreaterThan(before);
  });
}

test("dragging an offset across zero changes the binary operator", async ({
  page
}) => {
  const expression = page.getByLabel("Geometry expression");
  await expression.fill("Translation(width - 1 m, 2 m)");
  await expect(
    page.locator('[data-geometry-handle="Geometry position"]')
  ).toHaveAttribute("data-degrees-of-freedom", "xy");
  await drag(page, "Geometry position", 160, 0);
  await expect(expression).toHaveValue(
    /^Translation\(width \+ [^(),-]+ m, 2 m\)$/
  );
});

test("literal offsets unlock polygon rotation without replacing variables", async ({
  page
}) => {
  const expression = page.getByLabel("Geometry expression");
  const source =
    "[Translation(1 m, 1 m), Translation(5 m, width + 1 m), Translation(3 m, 5 m)]";
  await expression.fill(source);
  const rotation = page.locator('[data-geometry-handle="Polygon rotation"]');
  await expect(rotation).toHaveAttribute("data-degrees-of-freedom", "rotation");
  await drag(page, "Polygon rotation", 60, 30);
  await expect(expression).not.toHaveValue(source);
  await expect(expression).toHaveValue(/width [+-]/);
  await expect(page.getByRole("alert")).toHaveCount(0);
});

test("polygon translation moves only the axis editable on every vertex", async ({
  page
}) => {
  await page.getByLabel("Example").selectOption("Polygon");
  const center = page.locator('[data-geometry-handle="Polygon position"]');
  const rotation = page.locator('[data-geometry-handle="Polygon rotation"]');
  await expect(center).toHaveAttribute("data-degrees-of-freedom", "x");
  await expect(rotation).toHaveAttribute("aria-disabled", "true");
  await page.getByText("Component editability").click();
  const before = await polygonCoordinates(page, 3);
  const expression = page.getByLabel("Geometry expression");
  const initial = await expression.inputValue();
  await drag(page, "Polygon position", 40, -40);
  await expect(expression).not.toHaveValue(initial);
  await expect(expression).toHaveValue(/width/);
  const after = await polygonCoordinates(page, 3);
  const delta = after[0].x - before[0].x;
  expect(delta).toBeGreaterThan(0);
  for (let index = 0; index < before.length; index += 1) {
    expect(after[index].x - before[index].x).toBeCloseTo(delta, 8);
    expect(after[index].y).toBeCloseTo(before[index].y, 8);
  }
});

test("polygon center and rotation are locked when both axes contain variables", async ({
  page
}) => {
  const expression = page.getByLabel("Geometry expression");
  const source =
    "[Translation(width, 1 m), Translation(5 m, width), Translation(3 m, 5 m)]";
  await expression.fill(source);
  const center = page.locator('[data-geometry-handle="Polygon position"]');
  const rotation = page.locator('[data-geometry-handle="Polygon rotation"]');
  await expect(center).toHaveAttribute("aria-disabled", "true");
  await expect(rotation).toHaveAttribute("aria-disabled", "true");
  await drag(page, "Polygon position", 50, 50);
  await drag(page, "Polygon rotation", 50, 50);
  await expect(expression).toHaveValue(source);
});

test("polygon translation can move vertically when x is locked", async ({
  page
}) => {
  const expression = page.getByLabel("Geometry expression");
  const source =
    "[Translation(width, 1 m), Translation(5 m, 2 m), Translation(3 m, 5 m)]";
  await expression.fill(source);
  const center = page.locator('[data-geometry-handle="Polygon position"]');
  await expect(center).toHaveAttribute("data-degrees-of-freedom", "y");
  await page.getByText("Component editability").click();
  const before = await polygonCoordinates(page, 3);
  await drag(page, "Polygon position", 40, -40);
  await expect(expression).not.toHaveValue(source);
  await expect(expression).toHaveValue(/width/);
  const after = await polygonCoordinates(page, 3);
  const delta = after[0].y - before[0].y;
  expect(delta).toBeGreaterThan(0);
  for (let index = 0; index < before.length; index += 1) {
    expect(after[index].y - before[index].y).toBeCloseTo(delta, 8);
    expect(after[index].x).toBeCloseTo(before[index].x, 8);
  }
});

test("polygon translation moves both axes when all vertices are editable", async ({
  page
}) => {
  const expression = page.getByLabel("Geometry expression");
  const source =
    "[Translation(1 m, 1 m), Translation(5 m, 2 m), Translation(3 m, 5 m)]";
  await expression.fill(source);
  const center = page.locator('[data-geometry-handle="Polygon position"]');
  await expect(center).toHaveAttribute("data-degrees-of-freedom", "xy");
  await page.getByText("Component editability").click();
  const before = await polygonCoordinates(page, 3);
  await drag(page, "Polygon position", 40, -40);
  await expect(expression).not.toHaveValue(source);
  const after = await polygonCoordinates(page, 3);
  for (const axis of ["x", "y"]) {
    const delta = after[0][axis] - before[0][axis];
    expect(delta).toBeGreaterThan(0);
    for (let index = 1; index < before.length; index += 1) {
      expect(after[index][axis] - before[index][axis]).toBeCloseTo(delta, 8);
    }
  }
});

test("polygon rotation preserves the vertex-mean center and shape", async ({
  page
}) => {
  const expression = page.getByLabel("Geometry expression");
  const source =
    "[Translation(1 m, 1 m), Translation(5 m, 2 m), Translation(3 m, 5 m)]";
  await expression.fill(source);
  const center = page.locator('[data-geometry-handle="Polygon position"]');
  const rotation = page.locator('[data-geometry-handle="Polygon rotation"]');
  await expect(center).toHaveAttribute("data-degrees-of-freedom", "xy");
  await expect(rotation).toHaveAttribute("data-degrees-of-freedom", "rotation");
  await page.getByText("Component editability").click();
  const before = await polygonCoordinates(page, 3);
  await rotation.scrollIntoViewIfNeeded();
  const centerBox = await center.boundingBox();
  const rotationBox = await rotation.boundingBox();
  expect(centerBox).not.toBeNull();
  expect(rotationBox).not.toBeNull();
  const cx = centerBox.x + centerBox.width / 2;
  const cy = centerBox.y + centerBox.height / 2;
  const hx = rotationBox.x + rotationBox.width / 2;
  const hy = rotationBox.y + rotationBox.height / 2;
  await page.mouse.move(hx, hy);
  await page.mouse.down();
  await page.mouse.move(cx - (hy - cy), cy + (hx - cx), { steps: 4 });
  await page.mouse.up();
  await expect(expression).not.toHaveValue(source);
  const after = await polygonCoordinates(page, 3);
  const mean = (points, axis) =>
    points.reduce((sum, point) => sum + point[axis] / points.length, 0);
  const resolution = 0.0001;
  for (const axis of ["x", "y"]) {
    expect(
      Math.abs(mean(after, axis) - mean(before, axis))
    ).toBeLessThanOrEqual(resolution / 2 + Number.EPSILON);
  }
  const bx = before[0].x - mean(before, "x");
  const by = before[0].y - mean(before, "y");
  const ax = after[0].x - mean(after, "x");
  const ay = after[0].y - mean(after, "y");
  expect(Math.abs(Math.hypot(ax, ay) - Math.hypot(bx, by))).toBeLessThanOrEqual(
    Math.SQRT2 * resolution
  );
  expect(Math.abs(ax * bx + ay * by)).toBeLessThanOrEqual(
    resolution * (Math.abs(bx) + Math.abs(by))
  );
  for (let index = 1; index < before.length; index += 1) {
    expect(
      Math.abs(
        Math.hypot(after[index].x - after[0].x, after[index].y - after[0].y) -
          Math.hypot(
            before[index].x - before[0].x,
            before[index].y - before[0].y
          )
      )
    ).toBeLessThanOrEqual(Math.SQRT2 * resolution);
  }
});

test("clicking a polygon edge adds an editable midpoint", async ({ page }) => {
  await page.getByLabel("Example").selectOption("Polygon");
  const edge = page.getByRole("button", { name: "Add vertex on edge 1" });
  await expect(page.locator("[data-polygon-edge]")).toHaveCount(3);
  await edge.click();
  const expression = page.getByLabel("Geometry expression");
  await expect(expression).toHaveValue(
    "[Translation(1 m, 1 m), Translation(3 m, 1.5 m), Translation(5 m, width), Translation(3 m, 5 m)]"
  );
  await expect(page.locator("[data-polygon-edge]")).toHaveCount(4);
  await drag(page, "Vertex 2", 30, 0);
  await expect(expression).toHaveValue(/Translation\([^(),]+ m, 1.5 m\)/);
  await expect(expression).toHaveValue(/Translation\(5 m, width\)/);
});

test("pressed polygon handles keep a bounded focus indicator", async ({
  page
}) => {
  await page.getByLabel("Example").selectOption("Polygon");
  const edge = page.getByRole("button", { name: "Add vertex on edge 1" });
  await edge.scrollIntoViewIfNeeded();
  const bounds = await edge.boundingBox();
  expect(bounds).not.toBeNull();
  await page.mouse.move(
    bounds.x + bounds.width / 2,
    bounds.y + bounds.height / 2
  );
  await page.mouse.down();
  await expect(edge).toHaveCSS("outline-style", "none");
  const focus = page.locator('[data-polygon-edge-focus="0"]');
  await expect(focus).toBeVisible();
  const focusBounds = await focus.boundingBox();
  expect(focusBounds.width).toBeLessThan(bounds.width * 2);
  expect(focusBounds.height).toBeLessThan(bounds.height * 2);
  await page.mouse.up();
});

test("the closing polygon edge can be bisected using the keyboard", async ({
  page
}) => {
  await page.getByLabel("Example").selectOption("Polygon");
  const edge = page.getByRole("button", { name: "Add vertex on edge 3" });
  await edge.focus();
  await page.keyboard.press("Enter");
  await expect(page.getByLabel("Geometry expression")).toHaveValue(
    "[Translation(1 m, 1 m), Translation(5 m, width), Translation(3 m, 5 m), Translation(2 m, 3 m)]"
  );
});

test("polygon vertex removal preserves the other expressions", async ({
  page
}) => {
  await page.getByLabel("Example").selectOption("Polygon");
  await expect(page.locator("[data-polygon-remove]")).toHaveCount(0);
  await page.getByRole("button", { name: "Add vertex on edge 1" }).click();
  await expect(page.locator("[data-polygon-remove]")).toHaveCount(4);
  await page.getByRole("button", { name: "Remove vertex 2" }).click();
  await expect(page.getByLabel("Geometry expression")).toHaveValue(
    /\[Translation\(1 m, 1 m\),\s*Translation\(5 m, width\), Translation\(3 m, 5 m\)\]/
  );
  await expect(page.locator("[data-polygon-remove]")).toHaveCount(0);
});

test("a variable-dependent polygon vertex can be removed with the keyboard", async ({
  page
}) => {
  await page.getByLabel("Example").selectOption("Polygon");
  await page.getByRole("button", { name: "Add vertex on edge 1" }).click();
  const remove = page.getByRole("button", { name: "Remove vertex 3" });
  await remove.focus();
  await page.keyboard.press("Enter");
  await expect(page.getByLabel("Geometry expression")).toHaveValue(
    /\[Translation\(1 m, 1 m\), Translation\(3 m, 1.5 m\),\s*Translation\(3 m, 5 m\)\]/
  );
});

test("circle radius drag keeps the circle constructor", async ({ page }) => {
  await page.getByLabel("Example").selectOption("Circle");
  await expect(
    page.locator('[data-geometry-handle="Geometry radius"]')
  ).toBeVisible();
  await drag(page, "Geometry radius", 50, 0);
  await expect(page.getByLabel("Geometry expression")).toHaveValue(
    /Ellipse\(Translation\(4 m, 3 m\), [^(),]+ m\)/
  );
});

test("a variable radius remains a locked circle handle", async ({ page }) => {
  await page
    .getByLabel("Geometry expression")
    .fill("Ellipse(Translation(4 m, 3 m), width)");
  await expect(
    page.locator('[data-geometry-handle="Geometry radius"]')
  ).toHaveAttribute("aria-disabled", "true");
  await expect(
    page.locator('[data-geometry-handle="Geometry x size"]')
  ).toHaveCount(0);
});

for (const [label, change, error] of [
  [
    "missing representation",
    (result) => {
      delete result.representation;
    },
    "Invalid language-server string"
  ],
  [
    "unknown geometry type",
    (result) => {
      result.type = "UnknownGeometry";
    },
    "Invalid geometry type or representation"
  ],
  [
    "unknown component",
    (result) => {
      result.components[0].id = "unexpected";
    },
    "Invalid geometry handle component"
  ],
  [
    "incomplete component layout",
    (result) => {
      result.components = result.components.filter(
        (component) => component.id !== "center.x"
      );
    },
    "Invalid geometry component layout"
  ],
  [
    "extra known component in a non-polygon layout",
    (result) => {
      result.components.push({ ...result.components[0], id: "corner.2.x" });
    },
    "Invalid geometry component layout"
  ]
]) {
  test(`rejects ${label} from the service`, async ({ page }) => {
    const serviceUrl = new URL(page.url()).searchParams.get("service");
    await page.routeWebSocket(serviceUrl, (socket) => {
      const server = socket.connectToServer();
      server.onMessage((message) => {
        const response = JSON.parse(message);
        if (response.result?.representation) {
          change(response.result);
        }
        socket.send(JSON.stringify(response));
      });
    });
    await page.reload();
    await expect(page.getByRole("alert")).toHaveText(error);
    await expect(page.locator("[data-geometry-overlay]")).toHaveCount(0);
  });
}

test("rejects polygon components that are out of vertex order", async ({
  page
}) => {
  const serviceUrl = new URL(page.url()).searchParams.get("service");
  await page.routeWebSocket(serviceUrl, (socket) => {
    const server = socket.connectToServer();
    server.onMessage((message) => {
      const response = JSON.parse(message);
      if (response.result?.type === "Polygon") {
        response.result.components.reverse();
      }
      socket.send(JSON.stringify(response));
    });
  });
  await page.reload();
  await page.getByLabel("Example").selectOption("Polygon");
  await expect(page.getByRole("alert")).toHaveText(
    "Invalid geometry component layout"
  );
});

test("switching rectangle styles selects the corresponding handles", async ({
  page
}) => {
  const corner = page.locator('[data-geometry-handle="Corner 1"]');
  const size = page.locator('[data-geometry-handle="Geometry x size"]');
  await expect(corner).toHaveCount(0);
  await expect(size).toHaveAttribute("aria-disabled", "false");

  await page.getByLabel("Example").selectOption("Rectangle corners");
  await expect(corner).toHaveAttribute("aria-disabled", "false");
  await expect(size).toHaveAttribute("aria-disabled", "true");

  await page.getByLabel("Example").selectOption("Rectangle");
  await expect(corner).toHaveCount(0);
  await expect(size).toHaveAttribute("aria-disabled", "false");
});

test("switching ellipse styles selects radius or axis handles", async ({
  page
}) => {
  const radius = page.locator('[data-geometry-handle="Geometry radius"]');
  const xSize = page.locator('[data-geometry-handle="Geometry x size"]');
  const ySize = page.locator('[data-geometry-handle="Geometry y size"]');
  await page.getByLabel("Example").selectOption("Circle");
  await expect(radius).toHaveAttribute("aria-disabled", "false");
  await expect(xSize).toHaveCount(0);
  await expect(ySize).toHaveCount(0);

  await page.getByLabel("Example").selectOption("Ellipse");
  await expect(radius).toHaveCount(0);
  await expect(xSize).toHaveAttribute("aria-disabled", "false");
  await expect(ySize).toHaveAttribute("aria-disabled", "false");
  await drag(page, "Geometry x size", 35, 0);
  await expect(page.getByLabel("Geometry expression")).not.toHaveValue(
    "Ellipse(Pose(4 m, 3 m, 30 deg), 2 m, 1 m)"
  );
});

for (const example of ["Pose", "Twist"]) {
  test(`${example} heading remains draggable`, async ({ page }) => {
    await page.getByLabel("Example").selectOption(example);
    const expression = page.getByLabel("Geometry expression");
    const original = await expression.inputValue();
    const handle = page.locator('[data-geometry-handle="Geometry heading"]');
    await expect(handle).toHaveAttribute("data-degrees-of-freedom", "rotation");
    await drag(page, "Geometry heading", 0, -30);
    await expect(expression).not.toHaveValue(original);
  });
}

test("rectangle corner drag previews before committing", async ({ page }) => {
  await page.getByLabel("Example").selectOption("Rectangle corners");
  const handle = page.locator('[data-geometry-handle="Corner 1"]');
  await handle.scrollIntoViewIfNeeded();
  const box = await handle.boundingBox();
  expect(box).not.toBeNull();
  const outline = page.locator('[data-geometry-overlay="Rectangle"] rect');
  await expect(outline).toHaveAttribute("width", "4");
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2 + 40, box.y + box.height / 2);
  await expect(outline).not.toHaveAttribute("width", "4");
  await expect(page.getByLabel("Geometry expression")).toHaveValue(
    "Rectangle(Translation(2 m, 1 m), Translation(6 m, 4 m))"
  );
  await page.mouse.up();
  await expect(page.getByLabel("Geometry expression")).toHaveValue(
    /Translation\([^(),]+ m, 1 m\), Translation\(6 m, 4 m\)/
  );
});

test("polar translation is displayed as read-only", async ({ page }) => {
  await page.getByLabel("Example").selectOption("Polar translation (locked)");
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(handle).toHaveAttribute("fill", "#777");
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "locked");
  await expect(handle).toHaveAttribute("aria-disabled", "true");
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "not-allowed");
  await drag(page, "Geometry position", 40, 0);
  await expect(page.getByLabel("Geometry expression")).toHaveValue(
    "Translation(3 m, Rotation(45 deg))"
  );
});
