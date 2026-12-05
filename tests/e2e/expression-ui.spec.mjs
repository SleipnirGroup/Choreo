import { expect, test as base } from "@playwright/test";
import { createServer } from "vite";
import { fileURLToPath } from "node:url";
import { startExpressionWebSocketServer } from "../../expression-service-websocket/src/index.mjs";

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
  const assistance = page.getByRole("region", {
    name: "Expression assistance"
  });
  await expect(assistance).toContainText("current preview");
  await page.evaluate(() => window.fixture.resolveAnalysis(0, "stale preview"));
  await expect(assistance).not.toContainText("stale preview");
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
      } else if (request.method === "textDocument/completion") {
        result = {
          items: [
            {
              label: "width",
              kind: 6,
              detail: "Quantity",
              documentation: { kind: "plaintext", value: "" },
              insertTextFormat: 2,
              textEdit: {
                range: {
                  start: { line: 0, character: 0 },
                  end: { line: 0, character: 1 }
                },
                newText: "width$0"
              }
            }
          ]
        };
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
    page.getByRole("region", { name: "Expression assistance" })
  ).toContainText("Preview (Quantity): 2");
  await expect(
    page.getByRole("region", { name: "Expression assistance" })
  ).toContainText("Expected Pose, but this expression produces Quantity.");
  expect(methods).toContain("expression/setVariables");
  expect(methods).toContain("textDocument/completion");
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
      } else if (request.method === "textDocument/completion") {
        result = {
          items: [
            {
              label: "Pose",
              kind: 4,
              detail: "Pose",
              documentation: { kind: "plaintext", value: "" },
              insertTextFormat: 2,
              textEdit: {
                range: {
                  start: { line: 0, character: 5 },
                  end: { line: 0, character: 9 }
                },
                newText: "Pose(${1:0 m}, ${2:0 m}, ${3:0 rad})$0"
              }
            }
          ]
        };
      }
      socket.send(JSON.stringify({ jsonrpc: "2.0", id: request.id, result }));
    });
  });
  await page.goto(
    fixtureUrl.replace("expression-ui.html", "expression-service-ui.html")
  );
  await page.evaluate(() => window.serviceFixture.start());
  const input = page.getByRole("textbox", { name: "Standalone expression" });
  await input.fill("call(Pose)");
  await input.press("ArrowLeft");
  await expect(page.getByRole("option", { name: "Pose" })).toBeVisible();
  await input.press("Enter");
  await expect(input).toHaveValue("call(Pose(0 m, 0 m, 0 rad))");

  const selectedText = () =>
    input.evaluate((element) =>
      element.value.slice(element.selectionStart, element.selectionEnd)
    );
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
  await expect(input).toHaveValue(expected);
  expect(
    await input.evaluate((element) => [
      element.selectionStart,
      element.selectionEnd
    ])
  ).toEqual([expected.length - 1, expected.length - 1]);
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
      } else if (request.method === "textDocument/completion") {
        result = {
          items: [
            {
              label: "Pose(x, y, heading)",
              kind: 4,
              detail: "Pose",
              documentation: {
                kind: "plaintext",
                value: "Pose(x: Length, y: Length, heading: Angle) -> Pose"
              },
              insertTextFormat: 2,
              textEdit: {
                range: {
                  start: { line: 0, character: 0 },
                  end: { line: 0, character: 2 }
                },
                newText: "Pose(${1:0 m}, ${2:0 m}, ${3:0 rad})$0"
              }
            },
            {
              label: "Pose(translation, rotation)",
              kind: 4,
              detail: "Pose",
              documentation: {
                kind: "plaintext",
                value:
                  "Pose(translation: Translation, rotation: Rotation) -> Pose"
              },
              insertTextFormat: 2,
              textEdit: {
                range: {
                  start: { line: 0, character: 0 },
                  end: { line: 0, character: 2 }
                },
                newText:
                  "Pose(${1:Translation(0 m, 0 m)}, ${2:Rotation(0 rad)})$0"
              }
            }
          ]
        };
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
    page.getByRole("option", { name: "Pose(x, y, heading)" })
  ).toBeVisible();
  await page
    .getByRole("option", { name: "Pose(translation, rotation)" })
    .click();
  await expect(input).toHaveValue(
    "Pose(Translation(0 m, 0 m), Rotation(0 rad))"
  );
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
  expect(connections[1].methods).toEqual([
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
      } else if (request.method === "textDocument/completion") {
        result = { items: [] };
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

for (const overload of [
  {
    name: "rotation components",
    prefix: "Rot",
    label: "Rotation(cos, sin)",
    text: "Rotation(1, 0)",
    firstArgument: "1",
    secondArgument: "0"
  },
  {
    name: "dimensioned circle",
    prefix: "Ell",
    label: "Ellipse(center: Translation, radius: Length)",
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
      await expect(input).toHaveValue(overload.text);
      await expect
        .poll(() =>
          input.evaluate((element) =>
            element.value.slice(element.selectionStart, element.selectionEnd)
          )
        )
        .toBe(overload.firstArgument);
      await input.press("Tab");
      await expect
        .poll(() =>
          input.evaluate((element) =>
            element.value.slice(element.selectionStart, element.selectionEnd)
          )
        )
        .toBe(overload.secondArgument);
      await input.press("Tab");
      await expect(input).toBeFocused();
      await expect
        .poll(() => input.evaluate((element) => element.selectionStart))
        .toBe(overload.text.length);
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
      name: "Pose(x, y, heading)",
      exact: true
    });
    await expect(geometry).toBeVisible();
    await input.fill("wid");
    await page.getByRole("option", { name: "width", exact: true }).click();
    await expect(
      page.getByRole("region", { name: "Expression assistance" })
    ).toContainText("Preview (Quantity, meter): 2");
    await page.evaluate(() => window.serviceFixture.stop());
  } finally {
    await server.close();
  }
  expect(errors).toEqual([]);
});
