import { expect, test as base } from "@playwright/test";
import { createServer } from "vite";
import { fileURLToPath } from "node:url";
import { startExpressionWebSocketServer } from "../../expression/service/websocket/src/index.mjs";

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
      root: fileURLToPath(new URL("../../expression/ui/demo", import.meta.url)),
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

async function selectExample(page, name) {
  const shape = name.startsWith("Polar translation")
    ? "Translation"
    : name.split(/[ (]/)[0];
  if ((await page.getByLabel("Shape").inputValue()) !== shape) {
    await page.getByLabel("Shape").selectOption(shape);
  }
  await page.getByLabel("Representation").selectOption(name);
}

async function drag(page, label, dx, dy) {
  const expression = await page
    .getByRole("textbox", { name: "Expression", exact: true })
    .textContent();
  await expect(
    page.getByRole("img", { name: "Geometry editor" })
  ).toHaveAttribute("data-analyzed-expression", expression);
  await waitForEditorAssistance(page);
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

async function setExpression(page, source) {
  const editor = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  await editor.focus();
  await editor.press("Control+A");
  await page.keyboard.insertText(source);
  await expect(
    page.getByRole("img", { name: "Geometry editor" })
  ).toHaveAttribute("data-analyzed-expression", source);
}

async function waitForEditorAssistance(page) {
  await expect(
    page.getByRole("status", { name: "Expression preview" })
  ).toHaveAttribute("aria-busy", "false");
  await expect(
    page.getByText("Updating suggestions...", { exact: true })
  ).toHaveCount(0);
}

async function polygonCoordinates(page, count) {
  const expression = await page
    .getByRole("textbox", { name: "Expression", exact: true })
    .textContent();
  await expect(
    page.getByRole("img", { name: "Geometry editor" })
  ).toHaveAttribute("data-analyzed-expression", expression);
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

test("shape selection resets the available representation and expression", async ({
  page
}) => {
  const shape = page.getByLabel("Shape");
  const representation = page.getByLabel("Representation");
  const editor = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  await representation.selectOption("Rectangle corners");
  await expect(editor).toHaveText(
    "Rectangle(Pose(2 m, 1 m, 20 deg), Translation(6 m, 4 m))"
  );
  await shape.selectOption("Polygon");
  await expect(representation).toHaveValue("Polygon");
  await expect(representation.locator("option")).toHaveCount(6);
  await representation.selectOption("Polygon (inscribed circle, flat)");
  await expect(editor).toHaveText("Inscribed(4 m, 3 m, 30 deg, 1.5 m, 6)");
  await shape.selectOption("Rectangle");
  await expect(representation).toHaveValue("Rectangle");
  await expect(representation.locator("option")).toHaveCount(4);
  await expect(editor).toHaveText(
    "Rectangle(Pose(3 m, width, 30 deg), 3 m, 2 m)"
  );
  await shape.selectOption("Distance");
  await expect(representation.locator("option")).toHaveCount(1);
  await expect(editor).toHaveText("width + 1 m");
});

test("the editor draft and geometry handles edit the same expression", async ({
  page
}) => {
  await selectExample(page, "Translation");
  const editor = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(handle).toHaveAttribute("cx", "3");
  await setExpression(page, "Translation(4 m, 3 m)");
  await expect(editor).toBeFocused();
  await expect(handle).toHaveAttribute("cx", "4");
  await expect(handle).toHaveAttribute("cy", "3");
  await expect(page.locator("output")).toHaveText("Translation(3 m, 2 m)");
  await drag(page, "Geometry position", 40, 0);
  await expect(editor).not.toHaveText("Translation(4 m, 3 m)");
  await expect(page.locator("output")).toHaveText(await editor.textContent());
  await expect(handle).not.toHaveAttribute("cx", "4");
});

test("a released handle keeps its preview while rewritten geometry is analyzed", async ({
  page
}) => {
  const serviceUrl = new URL(page.url()).searchParams.get("service");
  let holdGeometry = false;
  let releaseGeometry;
  await page.routeWebSocket(serviceUrl, (socket) => {
    const server = socket.connectToServer();
    server.onMessage((data) => {
      const response = JSON.parse(data);
      if (holdGeometry && response.result?.representation) {
        holdGeometry = false;
        releaseGeometry = () => socket.send(data);
      } else {
        socket.send(data);
      }
    });
  });
  await page.reload();
  await expect(page.getByText("Connected", { exact: true })).toBeVisible();
  await selectExample(page, "Translation");
  const svg = page.getByRole("img", { name: "Geometry editor" });
  await expect(svg).toHaveAttribute(
    "data-analyzed-expression",
    "Translation(3 m, 2 m)"
  );
  await waitForEditorAssistance(page);
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await handle.scrollIntoViewIfNeeded();
  const box = await handle.boundingBox();
  const x = box.x + box.width / 2;
  const y = box.y + box.height / 2;
  await page.mouse.move(x, y);
  await page.mouse.down();
  await page.mouse.move(x + 40, y, { steps: 4 });
  const previewX = await handle.getAttribute("cx");
  expect(previewX).not.toBe("3");
  holdGeometry = true;
  await page.mouse.up();
  await expect.poll(() => Boolean(releaseGeometry)).toBe(true);
  await expect(handle).toHaveAttribute("cx", previewX);
  await expect(
    page.locator('[data-geometry-handle-icon="Geometry position"]')
  ).not.toHaveAttribute("stroke", "#777");
  releaseGeometry();
  await expect(svg).not.toHaveAttribute(
    "data-analyzed-expression",
    "Translation(3 m, 2 m)"
  );
  await expect
    .poll(async () => Number(await handle.getAttribute("cx")))
    .toBeCloseTo(Number(previewX), 4);

  releaseGeometry = undefined;
  const updatedBox = await handle.boundingBox();
  const updatedX = updatedBox.x + updatedBox.width / 2;
  const updatedY = updatedBox.y + updatedBox.height / 2;
  await page.mouse.move(updatedX, updatedY);
  await page.mouse.down();
  await page.mouse.move(updatedX + 40, updatedY, { steps: 4 });
  holdGeometry = true;
  await page.mouse.up();
  await expect.poll(() => Boolean(releaseGeometry)).toBe(true);
  await setExpression(page, "Translation(1 m, 1 m)");
  releaseGeometry();
  await expect(page.getByRole("alert")).toHaveText(
    "The expression changed during the geometry edit."
  );
  await expect(
    page.getByRole("textbox", { name: "Expression", exact: true })
  ).toHaveText("Translation(1 m, 1 m)");
});

test("invalid drafts remove stale geometry and recover after correction", async ({
  page
}) => {
  const editor = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  await editor.focus();
  await editor.press("Control+A");
  await page.keyboard.insertText("Translation(4 m,");
  await expect(
    page.getByRole("status", { name: "Geometry analysis" })
  ).toBeVisible();
  await expect(page.locator("[data-geometry-overlay]")).toHaveCount(0);
  await setExpression(page, "Translation(4 m, 3 m)");
  await expect(
    page.getByRole("status", { name: "Geometry analysis" })
  ).toHaveCount(0);
  await expect(
    page.locator('[data-geometry-overlay="Translation"]')
  ).toBeVisible();
});

test("partially locked positions show only the editable axis", async ({
  page
}) => {
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "x");
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "ew-resize");

  await setExpression(page, "Translation(width, 2 m)");
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "y");
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "ns-resize");
});

test("unrestricted positions use grab and grabbing cursors", async ({
  page
}) => {
  await selectExample(page, "Translation");
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "xy");
  await waitForEditorAssistance(page);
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
  await selectExample(page, "Translation");
  const guide = page.locator('[data-geometry-guide="translation"]');
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(guide).toHaveAttribute("x1", "0");
  await expect(guide).toHaveAttribute("y1", "0");
  await expect(guide).toHaveAttribute("x2", await handle.getAttribute("cx"));
  await expect(guide).toHaveAttribute("y2", await handle.getAttribute("cy"));
  await expect(guide).toHaveCSS("pointer-events", "none");
  await waitForEditorAssistance(page);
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
  await selectExample(page, "Rotation");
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
    await setExpression(page, `Rotation(${angle} deg)`);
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
  await setExpression(page, "Rotation(0 deg)");
  const sector = page.locator('[data-geometry-guide="rotation-sector"]');
  await expect(sector).toHaveCount(1);
  expect(
    await sector.evaluate((path) => path.isPointInFill({ x: 0.2, y: 0.1 }))
  ).toBe(false);
});

test("transform guides connect the origin, position, and heading handles", async ({
  page
}) => {
  await selectExample(page, "Transform");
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
  await selectExample(page, "Transform");
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  const original = await expression.textContent();
  const sector = page.locator('[data-geometry-guide="rotation-sector"]');
  const initialPath = await sector.getAttribute("d");
  const handle = page.locator('[data-geometry-handle="Geometry heading"]');
  await waitForEditorAssistance(page);
  await handle.scrollIntoViewIfNeeded();
  const box = await handle.boundingBox();
  expect(box).not.toBeNull();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2 - 30);
  await expect(sector).not.toHaveAttribute("d", initialPath);
  await expect(expression).toHaveText(original);
  await page.mouse.up();
  await expect(expression).not.toHaveText(original);
});

test("rotated size handles use grab cursors", async ({ page }) => {
  const x = page.locator('[data-geometry-handle="Geometry x size"]');
  const y = page.locator('[data-geometry-handle="Geometry y size"]');
  await expect(x).toHaveAttribute("data-degrees-of-freedom", "x");
  await expect(y).toHaveAttribute("data-degrees-of-freedom", "y");
  await waitForEditorAssistance(page);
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
  await waitForEditorAssistance(page);
  const handle = page.locator('[data-geometry-handle="Geometry heading"]');
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "rotation");
  await expect(handle).toHaveAttribute("aria-disabled", "false");
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "grab");
  await page.mouse.down();
  await expect(handle).toHaveCSS("cursor", "grabbing");
  await page.mouse.up();
  await expect(handle).toHaveCSS("cursor", "grab");
});

test("diagonal host frame transforms use grab cursors", async ({ page }) => {
  await selectExample(page, "Translation");
  await setExpression(page, "Translation(3 m, width)");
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
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  await drag(page, "Geometry position", 50, -30);
  await expect(expression).not.toHaveText(
    "Rectangle(Pose(3 m, width, 30 deg), 3 m, 2 m)"
  );
  await expect(expression).toHaveText(/width, 30 deg/);
  await expect(
    page.locator('[data-geometry-overlay="Rectangle"]')
  ).toBeVisible();
});

test("rotated rectangle sizing changes its local width only", async ({
  page
}) => {
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  const original = await expression.textContent();
  await drag(page, "Geometry x size", 60, -35);
  await expect(expression).not.toHaveText(original);
  await expect(expression).toHaveText(/width, 30 deg\), [^(),]+ m, 2 m/);
  await expect(page.getByRole("alert")).toHaveCount(0);
  await expect(
    page.getByRole("img", { name: "Geometry editor" })
  ).toHaveAttribute("data-analyzed-expression", await expression.textContent());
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
  await waitForEditorAssistance(page);
  await handle.scrollIntoViewIfNeeded();
  const box = await handle.boundingBox();
  expect(box).not.toBeNull();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2 + 40, box.y + box.height / 2);
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  await expect(expression).toHaveText(
    "Rectangle(Pose(3 m, width, 30 deg), 3 m, 2 m)"
  );
  const replacement = "Translation(1 m, 2 m)";
  await setExpression(page, replacement);
  await page.mouse.up();
  await expect(expression).toHaveText(replacement);
  await expect(
    page.locator('[data-geometry-overlay="Translation"]')
  ).toBeVisible();
});

test("polygon vertex drag preserves locked coordinates and other vertices", async ({
  page
}) => {
  await selectExample(page, "Polygon");
  await expect(page.locator('[data-geometry-overlay="Polygon"]')).toBeVisible();
  await drag(page, "Vertex 2", 40, -40);
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  await expect(expression).toHaveText(/Translation\([^(),]+ m, width\)/);
  await expect(expression).toHaveText(/Translation\(1 m, 1 m\)/);
  await expect(expression).toHaveText(/Translation\(3 m, 5 m\)/);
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
    const expression = page.getByRole("textbox", {
      name: "Expression",
      exact: true
    });
    const source = `Translation(${offset}, 2 m)`;
    await setExpression(page, source);
    const handle = page.locator('[data-geometry-handle="Geometry position"]');
    await expect(handle).toHaveAttribute("data-degrees-of-freedom", "xy");
    await page.getByText("Component editability").click();
    const x = page.locator("li").filter({ hasText: "x:" }).first();
    const before = Number.parseFloat((await x.textContent()).split(":")[1]);
    await drag(page, "Geometry position", 40, 0);
    await expect(expression).not.toHaveText(source);
    await expect(expression).toHaveText(/width/);
    await expect(
      page.getByRole("img", { name: "Geometry editor" })
    ).toHaveAttribute(
      "data-analyzed-expression",
      await expression.textContent()
    );
    const after = Number.parseFloat((await x.textContent()).split(":")[1]);
    expect(after).toBeGreaterThan(before);
  });
}

test("dragging an offset across zero changes the binary operator", async ({
  page
}) => {
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  await setExpression(page, "Translation(width - 1 m, 2 m)");
  await expect(
    page.locator('[data-geometry-handle="Geometry position"]')
  ).toHaveAttribute("data-degrees-of-freedom", "xy");
  await drag(page, "Geometry position", 160, 0);
  await expect(expression).toHaveText(
    /^Translation\(width \+ [^(),-]+ m, 2 m\)$/
  );
});

test("literal offsets unlock polygon rotation without replacing variables", async ({
  page
}) => {
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  const source =
    "[Translation(1 m, 1 m), Translation(5 m, width + 1 m), Translation(3 m, 5 m)]";
  await setExpression(page, source);
  const rotation = page.locator('[data-geometry-handle="Polygon rotation"]');
  await expect(rotation).toHaveAttribute("data-degrees-of-freedom", "rotation");
  await drag(page, "Polygon rotation", 60, 30);
  await expect(expression).not.toHaveText(source);
  await expect(expression).toHaveText(/width [+-]/);
  await expect(page.getByRole("alert")).toHaveCount(0);
});

test("polygon translation moves only the axis editable on every vertex", async ({
  page
}) => {
  await selectExample(page, "Polygon");
  const center = page.locator('[data-geometry-handle="Polygon position"]');
  const rotation = page.locator('[data-geometry-handle="Polygon rotation"]');
  await expect(center).toHaveAttribute("data-degrees-of-freedom", "x");
  await expect(rotation).toHaveAttribute("aria-disabled", "true");
  await page.getByText("Component editability").click();
  const before = await polygonCoordinates(page, 3);
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  const initial = await expression.textContent();
  await drag(page, "Polygon position", 40, -40);
  await expect(expression).not.toHaveText(initial);
  await expect(expression).toHaveText(/width/);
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
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  const source =
    "[Translation(width, 1 m), Translation(5 m, width), Translation(3 m, 5 m)]";
  await setExpression(page, source);
  const center = page.locator('[data-geometry-handle="Polygon position"]');
  const rotation = page.locator('[data-geometry-handle="Polygon rotation"]');
  await expect(center).toHaveAttribute("aria-disabled", "true");
  await expect(rotation).toHaveAttribute("aria-disabled", "true");
  await drag(page, "Polygon position", 50, 50);
  await drag(page, "Polygon rotation", 50, 50);
  await expect(expression).toHaveText(source);
});

test("polygon translation can move vertically when x is locked", async ({
  page
}) => {
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  const source =
    "[Translation(width, 1 m), Translation(5 m, 2 m), Translation(3 m, 5 m)]";
  await setExpression(page, source);
  const center = page.locator('[data-geometry-handle="Polygon position"]');
  await expect(center).toHaveAttribute("data-degrees-of-freedom", "y");
  await page.getByText("Component editability").click();
  const before = await polygonCoordinates(page, 3);
  await drag(page, "Polygon position", 40, -40);
  await expect(expression).not.toHaveText(source);
  await expect(expression).toHaveText(/width/);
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
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  const source =
    "[Translation(1 m, 1 m), Translation(5 m, 2 m), Translation(3 m, 5 m)]";
  await setExpression(page, source);
  const center = page.locator('[data-geometry-handle="Polygon position"]');
  await expect(center).toHaveAttribute("data-degrees-of-freedom", "xy");
  await page.getByText("Component editability").click();
  const before = await polygonCoordinates(page, 3);
  await drag(page, "Polygon position", 40, -40);
  await expect(expression).not.toHaveText(source);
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
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  const source =
    "[Translation(1 m, 1 m), Translation(5 m, 2 m), Translation(3 m, 5 m)]";
  await setExpression(page, source);
  const center = page.locator('[data-geometry-handle="Polygon position"]');
  const rotation = page.locator('[data-geometry-handle="Polygon rotation"]');
  await expect(center).toHaveAttribute("data-degrees-of-freedom", "xy");
  await expect(rotation).toHaveAttribute("data-degrees-of-freedom", "rotation");
  await page.getByText("Component editability").click();
  const before = await polygonCoordinates(page, 3);
  await waitForEditorAssistance(page);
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
  await expect(expression).not.toHaveText(source);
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
  await selectExample(page, "Polygon");
  const edge = page.getByRole("button", { name: "Add vertex on edge 1" });
  await expect(page.locator("[data-polygon-edge]")).toHaveCount(3);
  const background = page.locator('[data-handle-background="edge.0"]');
  const icon = page.locator('[data-polygon-action-icon="edge.0"]');
  await expect(edge).toHaveAttribute("fill", "transparent");
  await page.mouse.move(0, 0);
  await expect(icon).toBeVisible();
  const idleFill = Number(await background.getAttribute("fill-opacity"));
  const idleIcon = Number(await icon.getAttribute("opacity"));
  expect(idleFill).toBeGreaterThan(0);
  expect(idleFill).toBeLessThan(1);
  await edge.hover();
  const activeFill = Number(await background.getAttribute("fill-opacity"));
  expect(activeFill).toBeGreaterThan(idleFill);
  expect(activeFill).toBeLessThan(1);
  expect(Number(await icon.getAttribute("opacity"))).toBeGreaterThan(idleIcon);
  await edge.click();
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  await expect(expression).toHaveText(
    "[Translation(1 m, 1 m), Translation(3 m, 1.5 m), Translation(5 m, width), Translation(3 m, 5 m)]"
  );
  await expect(page.locator("[data-polygon-edge]")).toHaveCount(4);
  await drag(page, "Vertex 2", 30, 0);
  await expect(expression).toHaveText(/Translation\([^(),]+ m, 1.5 m\)/);
  await expect(expression).toHaveText(/Translation\(5 m, width\)/);
});

test("pressed polygon handles keep a bounded focus indicator", async ({
  page
}) => {
  await selectExample(page, "Polygon");
  const edge = page.getByRole("button", { name: "Add vertex on edge 1" });
  await waitForEditorAssistance(page);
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
  await selectExample(page, "Polygon");
  const edge = page.getByRole("button", { name: "Add vertex on edge 3" });
  await edge.focus();
  await page.keyboard.press("Enter");
  await expect(
    page.getByRole("textbox", { name: "Expression", exact: true })
  ).toHaveText(
    "[Translation(1 m, 1 m), Translation(5 m, width), Translation(3 m, 5 m), Translation(2 m, 3 m)]"
  );
});

test("polygon vertex removal preserves the other expressions", async ({
  page
}) => {
  await selectExample(page, "Polygon");
  await expect(page.locator("[data-polygon-remove]")).toHaveCount(0);
  await page.getByRole("button", { name: "Add vertex on edge 1" }).click();
  await expect(page.locator("[data-polygon-remove]")).toHaveCount(4);
  await page.getByRole("button", { name: "Remove vertex 2" }).click();
  await expect(
    page.getByRole("textbox", { name: "Expression", exact: true })
  ).toHaveText(
    /\[Translation\(1 m, 1 m\),\s*Translation\(5 m, width\), Translation\(3 m, 5 m\)\]/
  );
  await expect(page.locator("[data-polygon-remove]")).toHaveCount(0);
});

test("a variable-dependent polygon vertex can be removed with the keyboard", async ({
  page
}) => {
  await selectExample(page, "Polygon");
  await page.getByRole("button", { name: "Add vertex on edge 1" }).click();
  const remove = page.getByRole("button", { name: "Remove vertex 3" });
  await remove.focus();
  await page.keyboard.press("Enter");
  await expect(
    page.getByRole("textbox", { name: "Expression", exact: true })
  ).toHaveText(
    /\[Translation\(1 m, 1 m\), Translation\(3 m, 1.5 m\),\s*Translation\(3 m, 5 m\)\]/
  );
});

test("circle radius drag keeps the circle constructor", async ({ page }) => {
  await selectExample(page, "Circle");
  await expect(
    page.locator('[data-geometry-handle="Geometry radius"]')
  ).toBeVisible();
  await drag(page, "Geometry radius", 50, 0);
  await expect(
    page.getByRole("textbox", { name: "Expression", exact: true })
  ).toHaveText(/Ellipse\(Translation\(4 m, 3 m\), [^(),]+ m\)/);
});

test("a variable radius remains a locked circle handle", async ({ page }) => {
  await setExpression(page, "Ellipse(Translation(4 m, 3 m), width)");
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
    "unsupported Twist geometry",
    (result) => {
      result.type = "Twist";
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
    await expect(
      page.getByRole("status", { name: "Geometry analysis" })
    ).toHaveText(`Geometry: ${error}`);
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
  await selectExample(page, "Polygon");
  await expect(
    page.getByRole("status", { name: "Geometry analysis" })
  ).toHaveText("Geometry: Invalid geometry component layout");
});

test("additional examples demonstrate editable and locked geometry variants", async ({
  page
}) => {
  const examples = [
    [
      "Rectangle (flat)",
      "Rectangle(4 m, 3 m, 3 m, 2 m)",
      "Rectangle",
      "Geometry heading",
      true
    ],
    [
      "Rectangle (flat rotated)",
      "Rectangle(4 m, 3 m, 30 deg, 3 m, 2 m)",
      "Rectangle",
      "Geometry heading",
      false
    ],
    [
      "Ellipse (flat)",
      "Ellipse(4 m, 3 m, 2 m, 1 m)",
      "Ellipse",
      "Geometry heading",
      true
    ],
    [
      "Ellipse (flat rotated)",
      "Ellipse(4 m, 3 m, 30 deg, 2 m, 1 m)",
      "Ellipse",
      "Geometry heading",
      false
    ],
    [
      "Circle (flat)",
      "Ellipse(4 m, 3 m, 1.5 m)",
      "Ellipse",
      "Geometry radius",
      false
    ],
    [
      "Polygon (editable)",
      "[Translation(2 m, 1 m), Translation(6 m, 1 m), Translation(6 m, 4 m), Translation(2 m, 4 m)]",
      "Polygon",
      "Polygon rotation",
      false
    ],
    [
      "Pose (position only)",
      "Pose(3 m, 2 m)",
      "Pose",
      "Geometry heading",
      true
    ],
    ["Pose (heading only)", "Pose(45 deg)", "Pose", "Geometry position", true],
    [
      "Pose (nested)",
      "Pose(Translation(3 m, 2 m), Rotation(45 deg))",
      "Pose",
      "Geometry heading",
      false
    ],
    [
      "Translation (variable offset)",
      "Translation(width + 1 m, 2 m)",
      "Translation",
      "Geometry position",
      false
    ],
    [
      "Rotation (cos/sin, locked)",
      "Rotation(0.707, 0.707)",
      "Rotation",
      "Geometry heading",
      true
    ],
    [
      "Transform (between poses, locked)",
      "Transform(Pose(1 m, 1 m, 10 deg), Pose(4 m, 2 m, 45 deg))",
      "Transform",
      "Geometry position",
      true
    ]
  ];
  for (const [name, source, type, handle, locked] of examples) {
    await selectExample(page, name);
    await expect(
      page.getByRole("textbox", { name: "Expression", exact: true })
    ).toHaveText(source);
    await expect(
      page.getByRole("img", { name: "Geometry editor" })
    ).toHaveAttribute("data-analyzed-expression", source);
    await expect(
      page.locator(`[data-geometry-overlay="${type}"]`)
    ).toBeVisible();
    await expect(
      page.locator(`[data-geometry-handle="${handle}"]`)
    ).toHaveAttribute("aria-disabled", String(locked));
    if (name === "Polygon (editable)") {
      await expect(page.locator("[data-polygon-remove]")).toHaveCount(4);
    }
  }
});

test("regular polygon examples expose and edit their defining circles", async ({
  page
}) => {
  for (const [name, source, circle, constructor] of [
    [
      "Polygon (inscribed circle)",
      "Inscribed(Pose(4 m, 3 m, 30 deg), 1.5 m, 6)",
      "inscribed",
      "Inscribed"
    ],
    [
      "Polygon (circumscribed circle)",
      "Circumscribed(Pose(4 m, 3 m, 30 deg), 1.5 m, 6)",
      "circumscribed",
      "Circumscribed"
    ],
    [
      "Polygon (inscribed circle, flat)",
      "Inscribed(4 m, 3 m, 30 deg, 1.5 m, 6)",
      "inscribed",
      "Inscribed"
    ],
    [
      "Polygon (circumscribed circle, flat)",
      "Circumscribed(4 m, 3 m, 30 deg, 1.5 m, 6)",
      "circumscribed",
      "Circumscribed"
    ]
  ]) {
    await selectExample(page, name);
    const svg = page.getByRole("img", { name: "Geometry editor" });
    await expect(svg).toHaveAttribute("data-analyzed-expression", source);
    const outline = page.locator(`[data-regular-polygon-circle="${circle}"]`);
    await expect(outline).toHaveAttribute("r", "1.5");
    await expect(
      page.locator('[data-geometry-handle="Geometry heading"]')
    ).toHaveAttribute("aria-disabled", "false");
    await expect(
      page.locator('[data-geometry-handle="Geometry radius"]')
    ).toHaveAttribute("aria-disabled", "false");
    await expect(page.locator('[data-geometry-handle^="Vertex "]')).toHaveCount(
      0
    );
    await drag(page, "Geometry radius", 30, 0);
    const editor = page.getByRole("textbox", {
      name: "Expression",
      exact: true
    });
    await expect(editor).not.toHaveText(source);
    const rewritten = await editor.textContent();
    expect(rewritten.startsWith(`${constructor}(`)).toBe(true);
    expect(rewritten.endsWith(", 6)")).toBe(true);
    await expect(svg).toHaveAttribute("data-analyzed-expression", rewritten);
    await expect(outline).not.toHaveAttribute("r", "1.5");
  }
});

test("switching rectangle styles selects the corresponding handles", async ({
  page
}) => {
  const corner = page.locator('[data-geometry-handle="Corner 1"]');
  const size = page.locator('[data-geometry-handle="Geometry x size"]');
  await expect(corner).toHaveCount(0);
  await expect(size).toHaveAttribute("aria-disabled", "false");

  await selectExample(page, "Rectangle corners");
  await expect(corner).toHaveAttribute("aria-disabled", "false");
  await expect(size).toHaveAttribute("aria-disabled", "true");

  await selectExample(page, "Rectangle");
  await expect(corner).toHaveCount(0);
  await expect(size).toHaveAttribute("aria-disabled", "false");
});

test("switching ellipse styles selects radius or axis handles", async ({
  page
}) => {
  const radius = page.locator('[data-geometry-handle="Geometry radius"]');
  const xSize = page.locator('[data-geometry-handle="Geometry x size"]');
  const ySize = page.locator('[data-geometry-handle="Geometry y size"]');
  await selectExample(page, "Circle");
  await expect(radius).toHaveAttribute("aria-disabled", "false");
  await expect(xSize).toHaveCount(0);
  await expect(ySize).toHaveCount(0);

  await selectExample(page, "Ellipse");
  await expect(radius).toHaveCount(0);
  await expect(xSize).toHaveAttribute("aria-disabled", "false");
  await expect(ySize).toHaveAttribute("aria-disabled", "false");
  await drag(page, "Geometry x size", 35, 0);
  await expect(
    page.getByRole("textbox", { name: "Expression", exact: true })
  ).not.toHaveText("Ellipse(Pose(4 m, 3 m, 30 deg), 2 m, 1 m)");
});

test("Pose heading remains draggable", async ({ page }) => {
  await selectExample(page, "Pose");
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  const original = await expression.textContent();
  const handle = page.locator('[data-geometry-handle="Geometry heading"]');
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "rotation");
  await drag(page, "Geometry heading", 0, -30);
  await expect(expression).not.toHaveText(original);
});

test("rotation handles write degree literals rounded to 0.001 degree", async ({
  page
}) => {
  await setExpression(page, "Pose(3 m, 2 m, 0 rad)");
  await drag(page, "Geometry heading", 0, -30);
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  await expect(expression).toHaveText(
    /^Pose\(3 m, 2 m, -?\d+(?:\.\d{1,3})? deg\)$/
  );
});

for (const { name, source, handle, origin, reference } of [
  {
    name: "pose heading",
    source: "Pose(3 m, 2 m, 12 deg)",
    handle: "Geometry heading",
    origin: "Geometry position",
    reference: "Geometry heading"
  },
  {
    name: "rectangle corner heading",
    source: "Rectangle(Pose(2 m, 1 m, 12 deg), Translation(6 m, 4 m))",
    handle: "Corner 1 heading",
    origin: "Corner 1",
    reference: "Corner 1 heading"
  },
  {
    name: "polygon rotation",
    source:
      "[Translation(1 m, 1 m), Translation(5 m, 2 m), Translation(3 m, 5 m)]",
    handle: "Polygon rotation",
    origin: "Polygon position",
    reference: "Vertex 1"
  }
]) {
  test(`Shift snaps ${name} during drag`, async ({ page }) => {
    await setExpression(page, source);
    await waitForEditorAssistance(page);
    const handleLocator = page.locator(`[data-geometry-handle="${handle}"]`);
    await handleLocator.scrollIntoViewIfNeeded();
    const readAngle = () =>
      page.evaluate(
        ({ origin, reference }) => {
          const point = (label) => {
            const element = document.querySelector(
              `[data-geometry-handle="${label}"]`
            );
            return {
              x: Number(element.getAttribute("cx")),
              y: Number(element.getAttribute("cy"))
            };
          };
          const center = point(origin);
          const target = point(reference);
          return Math.atan2(target.y - center.y, target.x - center.x);
        },
        { origin, reference }
      );
    const initialAngle = await readAngle();
    const points = await page.evaluate(
      ({ handle, origin }) => {
        const element = document.querySelector(
          `[data-geometry-handle="${handle}"]`
        );
        const center = document.querySelector(
          `[data-geometry-handle="${origin}"]`
        );
        const cx = Number(center.getAttribute("cx"));
        const cy = Number(center.getAttribute("cy"));
        const x = Number(element.getAttribute("cx")) - cx;
        const y = Number(element.getAttribute("cy")) - cy;
        const matrix = element.getScreenCTM();
        const screen = (px, py) => new DOMPoint(px, py).matrixTransform(matrix);
        const rotated = (degrees) => {
          const angle = (degrees * Math.PI) / 180;
          return screen(
            cx + x * Math.cos(angle) - y * Math.sin(angle),
            cy + x * Math.sin(angle) + y * Math.cos(angle)
          );
        };
        return {
          start: screen(cx + x, cy + y),
          end: rotated(16),
          next: rotated(23),
          center: { x: cx, y: cy },
          radius: Math.hypot(x, y)
        };
      },
      { handle, origin }
    );
    const step = Math.PI / 36;
    const unsnapped = initialAngle + (16 * Math.PI) / 180;
    const snapped = Math.round(unsnapped / step) * step;
    await page.mouse.move(points.start.x, points.start.y);
    await page.mouse.down();
    await page.mouse.move(points.end.x, points.end.y);
    await expect.poll(readAngle).toBeCloseTo(unsnapped, 3);
    const guide = page.locator('[data-geometry-guide="rotation-snap"]');
    await expect(guide).toHaveCount(0);
    await page.keyboard.down("Shift");
    await expect.poll(readAngle).toBeCloseTo(snapped, 3);
    await expect(guide.locator("line")).toHaveCount(72);
    await expect(guide).toHaveAttribute("pointer-events", "none");
    const firstTick = guide.locator("line").first();
    expect(Number(await firstTick.getAttribute("y1"))).toBeCloseTo(
      points.center.y,
      5
    );
    expect(Number(await firstTick.getAttribute("x2"))).toBeCloseTo(
      points.center.x + points.radius + 0.08,
      5
    );
    const tickAngles = await guide
      .locator("line")
      .evaluateAll((lines) =>
        lines.map((line) =>
          Math.atan2(
            Number(line.getAttribute("y2")) - Number(line.getAttribute("y1")),
            Number(line.getAttribute("x2")) - Number(line.getAttribute("x1"))
          )
        )
      );
    for (let index = 0; index < tickAngles.length; index += 1) {
      expect(Math.cos(tickAngles[index])).toBeCloseTo(
        Math.cos(index * step),
        8
      );
      expect(Math.sin(tickAngles[index])).toBeCloseTo(
        Math.sin(index * step),
        8
      );
    }
    await page.keyboard.up("Shift");
    await expect.poll(readAngle).toBeCloseTo(unsnapped, 3);
    await expect(guide).toHaveCount(0);
    await page.keyboard.down("Shift");
    await expect.poll(readAngle).toBeCloseTo(snapped, 3);
    await expect(guide.locator("line")).toHaveCount(72);
    await page.mouse.move(points.next.x, points.next.y);
    const finalSnapped =
      Math.round((initialAngle + (23 * Math.PI) / 180) / step) * step;
    await expect.poll(readAngle).toBeCloseTo(finalSnapped, 3);
    await page.mouse.up();
    await page.keyboard.up("Shift");
    await expect(guide).toHaveCount(0);
    const editor = page.getByRole("textbox", {
      name: "Expression",
      exact: true
    });
    await expect(editor).not.toHaveText(source);
    const updated = await editor.textContent();
    await expect(
      page.getByRole("img", { name: "Geometry editor" })
    ).toHaveAttribute("data-analyzed-expression", updated);
    expect(await readAngle()).toBeCloseTo(finalSnapped, 3);
  });
}

test("Shift-clicking a rotation handle without moving does not edit", async ({
  page
}) => {
  const source = "Pose(3 m, 2 m, 12 deg)";
  await setExpression(page, source);
  const handle = page.locator('[data-geometry-handle="Geometry heading"]');
  await waitForEditorAssistance(page);
  await handle.scrollIntoViewIfNeeded();
  const box = await handle.boundingBox();
  expect(box).not.toBeNull();
  await page.keyboard.down("Shift");
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await expect(
    page.locator('[data-geometry-guide="rotation-snap"] line')
  ).toHaveCount(72);
  await page.mouse.up();
  await page.keyboard.up("Shift");
  await expect(
    page.locator('[data-geometry-guide="rotation-snap"]')
  ).toHaveCount(0);
  await expect(
    page.getByRole("textbox", { name: "Expression", exact: true })
  ).toHaveText(source);
});

test("Shift-dragging a position does not show rotation marks", async ({
  page
}) => {
  await setExpression(page, "Pose(3 m, 2 m, 12 deg)");
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await waitForEditorAssistance(page);
  await handle.scrollIntoViewIfNeeded();
  const box = await handle.boundingBox();
  expect(box).not.toBeNull();
  await page.keyboard.down("Shift");
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2 + 20, box.y + box.height / 2);
  await expect(
    page.locator('[data-geometry-guide="rotation-snap"]')
  ).toHaveCount(0);
  await page.mouse.up();
  await page.keyboard.up("Shift");
});

test("Shift-dragging a translation commits only the dominant axis", async ({
  page
}) => {
  await selectExample(page, "Translation");
  const control = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(
    page.getByRole("img", { name: "Geometry editor" })
  ).toHaveAttribute("data-analyzed-expression", "Translation(3 m, 2 m)");
  await expect(control).toHaveAttribute("cx", "3");
  await expect(control).toHaveAttribute("cy", "2");
  await waitForEditorAssistance(page);
  await control.scrollIntoViewIfNeeded();
  const box = await control.boundingBox();
  const x = box.x + box.width / 2;
  const y = box.y + box.height / 2;
  await page.mouse.move(x, y);
  await page.keyboard.down("Shift");
  await page.mouse.down();
  await page.mouse.move(x + 50, y - 20);
  await expect(control).toHaveAttribute("cy", "2");
  await page.mouse.up();
  await page.keyboard.up("Shift");
  const editor = page.getByRole("textbox", { name: "Expression", exact: true });
  await expect(editor).not.toHaveText("Translation(3 m, 2 m)");
  await expect(editor).toHaveText(/^Translation\([^,]+, 2 m\)$/);
  const rewritten = await editor.textContent();
  await expect(
    page.getByRole("img", { name: "Geometry editor" })
  ).toHaveAttribute("data-analyzed-expression", rewritten);
  await expect(control).toHaveAttribute("cy", "2");
  expect(Number(await control.getAttribute("cx"))).toBeGreaterThan(3);
});

test("rectangle corner drag previews before committing", async ({ page }) => {
  await selectExample(page, "Rectangle corners");
  await expect(
    page.getByRole("img", { name: "Geometry editor" })
  ).toHaveAttribute(
    "data-analyzed-expression",
    "Rectangle(Pose(2 m, 1 m, 20 deg), Translation(6 m, 4 m))"
  );
  const handle = page.locator('[data-geometry-handle="Corner 1"]');
  await waitForEditorAssistance(page);
  await handle.scrollIntoViewIfNeeded();
  const box = await handle.boundingBox();
  expect(box).not.toBeNull();
  const outline = page.locator('[data-geometry-overlay="Rectangle"] rect');
  const width = await outline.getAttribute("width");
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2 + 40, box.y + box.height / 2);
  await expect(outline).not.toHaveAttribute("width", width);
  await expect(
    page.getByRole("textbox", { name: "Expression", exact: true })
  ).toHaveText("Rectangle(Pose(2 m, 1 m, 20 deg), Translation(6 m, 4 m))");
  await page.mouse.up();
  await expect(
    page.getByRole("textbox", { name: "Expression", exact: true })
  ).toHaveText(
    /^Rectangle\(Pose\([^(),]+ m, 1 m, 20 deg\), Translation\(6 m, 4 m\)\)$/
  );
});

test("rectangle corner heading rotates about the first corner", async ({
  page
}) => {
  await selectExample(page, "Rectangle corners");
  const expression = page.getByRole("textbox", {
    name: "Expression",
    exact: true
  });
  const outline = page.locator('[data-geometry-overlay="Rectangle"] rect');
  await expect(
    page.getByRole("img", { name: "Geometry editor" })
  ).toHaveAttribute(
    "data-analyzed-expression",
    "Rectangle(Pose(2 m, 1 m, 20 deg), Translation(6 m, 4 m))"
  );
  const width = await outline.getAttribute("width");
  const height = await outline.getAttribute("height");
  await expect(
    page.locator('[data-geometry-handle="Corner 1 heading"]')
  ).toHaveAttribute("data-degrees-of-freedom", "rotation");
  await drag(page, "Corner 1 heading", 0, -30);
  await expect(expression).toHaveText(
    /^Rectangle\(Pose\(2 m, 1 m, [^(),]+ deg\), Translation\([^(),]+ m, [^(),]+ m\)\)$/
  );
  await expect(expression).not.toHaveText(/Translation\(6 m, 4 m\)/);
  // A rigid rotation preserves the rectangle's local size.
  expect(Number(await outline.getAttribute("width"))).toBeCloseTo(
    Number(width),
    2
  );
  expect(Number(await outline.getAttribute("height"))).toBeCloseTo(
    Number(height),
    2
  );
});

test("polar translation is displayed as read-only", async ({ page }) => {
  await selectExample(page, "Polar translation (locked)");
  await expect(
    page.getByRole("img", { name: "Geometry editor" })
  ).toHaveAttribute(
    "data-analyzed-expression",
    "Translation(3 m, Rotation(45 deg))"
  );
  const handle = page.locator('[data-geometry-handle="Geometry position"]');
  await expect(
    page.locator('[data-geometry-handle-icon="Geometry position"]')
  ).toHaveAttribute("stroke", "#777");
  await expect(handle).toHaveAttribute("data-degrees-of-freedom", "locked");
  await expect(handle).toHaveAttribute("aria-disabled", "true");
  await handle.hover();
  await expect(handle).toHaveCSS("cursor", "not-allowed");
  await drag(page, "Geometry position", 40, 0);
  await expect(
    page.getByRole("textbox", { name: "Expression", exact: true })
  ).toHaveText("Translation(3 m, Rotation(45 deg))");
});
