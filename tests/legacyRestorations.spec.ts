import { expect, test, type Page } from "@playwright/test";
import { createServer, type ViteDevServer } from "vite";

let server: ViteDevServer;
let origin: string;
const fixture = "/tests/workspaceFixture.tsx";
const fixtureHtml = `<!doctype html><div id="root"></div><script type="module">
  import RefreshRuntime from "/@react-refresh";
  RefreshRuntime.injectIntoGlobalHook(window);
  window.$RefreshReg$ = () => {};
  window.$RefreshSig$ = () => (type) => type;
  window.__vite_plugin_react_preamble_installed__ = true;
</script>`;

test.beforeAll(async () => {
  server = await createServer({
    logLevel: "error",
    plugins: [
      {
        name: "native-test-fixture",
        configureServer(vite) {
          vite.middlewares.use((request, response, next) => {
            if (request.url !== "/native-test") return next();
            response.setHeader("Content-Type", "text/html");
            response.end(fixtureHtml);
          });
        }
      }
    ],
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

async function mount(
  page: Page,
  requested = false,
  retained = false,
  codegenLanguage?: "Java" | "C++" | "Python",
  lastProject = false,
  nativeTest = false
) {
  if (!nativeTest) {
    await page.route(`${origin}/test`, (route) =>
      route.fulfill({ contentType: "text/html", body: fixtureHtml })
    );
  }
  await page.goto(`${origin}/${nativeTest ? "native-test" : "test"}`);
  await page.evaluate(
    async ({ file, requested, retained, codegenLanguage, lastProject }) => {
      const fixture = await import(file);
      if (lastProject) await fixture.seedLastProject();
      await fixture.mountWorkspace(requested, codegenLanguage, "", retained);
    },
    { file: fixture, requested, retained, codegenLanguage, lastProject }
  );
  if (retained) {
    await expect(page.getByRole("button", { name: "Main Menu" })).toBeVisible();
  }
}

test("native rebuilds confirm unsaved changes and reconnect without replacing the UI", async ({
  page
}) => {
  await mount(page, false, true, undefined, false, true);
  const before = await page.evaluate(async () => {
    const fixture = await import("/tests/workspaceFixture.tsx");
    const { doc, setup } = await import("/src/document/DocumentManager.ts");
    await setup();
    fixture.setAskResponses([false, true]);
    doc.setVariablesSource("unsaved native rebuild test");
    (
      window as typeof window & { nativeReloadElement: Element | null }
    ).nativeReloadElement = document.querySelector(".App");
    return fixture.nativeRebuildStatus().connections;
  });
  const first = "12345678-1234-1234-1234-123456789abc";
  await expect.poll(() => server.ws.clients.size).toBeGreaterThan(0);
  server.ws.send("choreo:native-ready", { version: first });
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const fixture = await import("/tests/workspaceFixture.tsx");
        return fixture.nativeRebuildStatus().messages.length;
      })
    )
    .toBe(1);
  expect(
    await page.evaluate(async () => {
      const fixture = await import("/tests/workspaceFixture.tsx");
      return fixture.nativeRebuildStatus().builds;
    })
  ).toEqual([]);

  const second = "abcdefab-1234-1234-1234-123456789abc";
  server.ws.send("choreo:native-ready", { version: second });
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const fixture = await import("/tests/workspaceFixture.tsx");
        return fixture.nativeRebuildStatus();
      })
    )
    .toMatchObject({ builds: [second], connections: before + 1 });
  const result = await page.evaluate(async () => {
    const fixture = await import("/tests/workspaceFixture.tsx");
    const { doc, projectSession } =
      await import("/src/document/DocumentManager.ts");
    return {
      ...fixture.nativeRebuildStatus(),
      source: doc.variablesSource,
      dirty: projectSession.isDirty,
      sameElement:
        (window as typeof window & { nativeReloadElement: Element | null })
          .nativeReloadElement === document.querySelector(".App")
    };
  });
  expect(result.messages).toHaveLength(2);
  expect(result.messages[1]).toContain("unsaved changes");
  expect(result.source).toBe("unsaved native rebuild test");
  expect(result.dirty).toBe(true);
  expect(result.sameElement).toBe(true);
});

test("restarting native services cancels generation and permits a new run", async ({
  page
}) => {
  await mount(page, false, true, undefined, false, true);
  await page.evaluate(async () => {
    const { setup } = await import("/src/document/DocumentManager.ts");
    await setup();
  });
  const field = page.getByRole("img", { name: "Field", exact: true });
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Missing field");
  await field.click({
    position: { x: bounds.width * 0.3, y: bounds.height * 0.7 }
  });
  await field.click({
    position: { x: bounds.width * 0.6, y: bounds.height * 0.7 }
  });
  await page.evaluate(async () => {
    const fixture = await import("/tests/workspaceFixture.tsx");
    fixture.holdGenerators();
    fixture.setAskResponses([true]);
  });
  const generate = page.getByRole("button", {
    name: "Generate Path",
    exact: true
  });
  await expect(generate).toBeEnabled();
  await generate.click();
  await expect(
    page.getByRole("button", { name: "Cancel Generation" })
  ).toBeEnabled();
  await expect.poll(() => server.ws.clients.size).toBeGreaterThan(0);
  const version = "12345678-1234-1234-1234-123456789abc";
  server.ws.send("choreo:native-ready", { version });
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const fixture = await import("/tests/workspaceFixture.tsx");
        return {
          cancellations: fixture.cancelCount(),
          builds: fixture.nativeRebuildStatus().builds
        };
      })
    )
    .toEqual({ cancellations: 1, builds: [version] });
  await expect(generate).toBeEnabled();
  await generate.click();
  await page.evaluate(async () => {
    const fixture = await import("/tests/workspaceFixture.tsx");
    fixture.finishGenerators();
  });
  await expect(generate).toBeEnabled();
});

test("a failed native restart preserves the current document and connection", async ({
  page
}) => {
  await mount(page, false, true, undefined, false, true);
  const before = await page.evaluate(async () => {
    const fixture = await import("/tests/workspaceFixture.tsx");
    const { doc, setup } = await import("/src/document/DocumentManager.ts");
    await setup();
    doc.setVariablesSource(`${doc.variablesSource}\n`);
    fixture.failNativeBuildActivation();
    fixture.setAskResponses([true]);
    return {
      source: doc.variablesSource,
      connections: fixture.nativeRebuildStatus().connections
    };
  });
  await expect.poll(() => server.ws.clients.size).toBeGreaterThan(0);
  server.ws.send("choreo:native-ready", {
    version: "12345678-1234-1234-1234-123456789abc"
  });
  await expect(
    page.getByText(/Could not restart native services/)
  ).toBeVisible();
  const after = await page.evaluate(async () => {
    const fixture = await import("/tests/workspaceFixture.tsx");
    const { doc, projectSession } =
      await import("/src/document/DocumentManager.ts");
    return {
      source: doc.variablesSource,
      connections: fixture.nativeRebuildStatus().connections,
      dirty: projectSession.isDirty
    };
  });
  expect(after).toEqual({ ...before, dirty: true });
});

test("a project transition waits for a native service restart", async ({
  page
}) => {
  await mount(page, false, true, undefined, false, true);
  const session = await page.evaluate(async () => {
    const fixture = await import("/tests/workspaceFixture.tsx");
    const { doc, setup } = await import("/src/document/DocumentManager.ts");
    await setup();
    fixture.holdNativeBuildActivation();
    fixture.setAskResponses([true]);
    return doc.sessionRevision;
  });
  await expect.poll(() => server.ws.clients.size).toBeGreaterThan(0);
  const version = "12345678-1234-1234-1234-123456789abc";
  server.ws.send("choreo:native-ready", { version });
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const fixture = await import("/tests/workspaceFixture.tsx");
        return fixture.nativeRebuildStatus().builds;
      })
    )
    .toEqual([version]);
  await page.evaluate(async () => {
    const { newProject } = await import("/src/document/DocumentManager.ts");
    void newProject(false, true);
  });
  await page.waitForTimeout(200);
  expect(
    await page.evaluate(async () => {
      const { doc } = await import("/src/document/DocumentManager.ts");
      return doc.sessionRevision;
    })
  ).toBe(session);
  await page.evaluate(async () => {
    const fixture = await import("/tests/workspaceFixture.tsx");
    fixture.finishNativeBuildActivation();
  });
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const { doc } = await import("/src/document/DocumentManager.ts");
        return doc.sessionRevision;
      })
    )
    .toBeGreaterThan(session);
});

test("the retained app reopens the last project without a CLI request", async ({
  page
}) => {
  await mount(page, false, true, undefined, true);
  await expect(page.locator('input[value="LastPath"]')).toBeVisible();
  await expect
    .poll(() =>
      page.evaluate(
        async () =>
          (await import("/src/document/DocumentManager.ts")).projectSession
            .currentLocation
      )
    )
    .toEqual({ root: "C:\\previous", fileName: "Previous.chor" });
});

test("the retained app opens, edits, and autosaves a requested project", async ({
  page
}) => {
  await mount(page, true, true);
  await expect(page.locator('input[value="RequestedPath"]')).toBeVisible();
  await page.getByRole("button", { name: "Variables", exact: true }).click();
  const editor = page
    .getByRole("complementary", { name: "Variables document" })
    .getByRole("textbox", { name: "Variables and robot configuration" });
  await editor.fill("length: Length = 2 m;");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedVariables(),
        fixture
      )
    )
    .toBe("length: Length = 2 m;");
  const state = await page.evaluate(async () => {
    const { doc, projectSession } =
      await import("/src/document/DocumentManager.ts");
    return {
      source: doc.variablesSource,
      location: projectSession.currentLocation,
      dirty: projectSession.isDirty
    };
  });
  expect(state.source).toBe("length: Length = 2 m;");
  expect(state.location).toEqual({
    root: "C:\\project",
    fileName: "Project.chor"
  });
  expect(state.dirty).toBe(false);
});

test("saving a new retained project names it after the chosen file", async ({
  page
}) => {
  await mount(page, false, true);
  await expect(page.locator('input[value="NewPath"]')).toBeVisible();
  await page.getByRole("button", { name: "Save Project", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const { doc, projectSession } =
          await import("/src/document/DocumentManager.ts");
        return { name: doc.name, location: projectSession.currentLocation };
      })
    )
    .toEqual({
      name: "Project",
      location: { root: "C:\\project", fileName: "Project.chor" }
    });
});

test("opening a project confirms unsaved changes before showing the chooser", async ({
  page
}) => {
  await mount(page, false, true);
  await expect(page.locator('input[value="NewPath"]')).toBeVisible();
  const result = await page.evaluate(async (file) => {
    const fixture = await import(file);
    const { doc, openProjectSelectFeedback, projectSession } =
      await import("/src/document/DocumentManager.ts");
    doc.pathlist.activePath.addWaypoint();
    fixture.setAskResponses([false, false]);
    await openProjectSelectFeedback();
    return {
      dialogs: fixture.recordedDialogCalls(),
      dirty: projectSession.isDirty,
      waypoints: doc.pathlist.activePath.params.waypoints.length
    };
  }, fixture);
  expect(result).toEqual({
    dialogs: ["ask", "ask"],
    dirty: true,
    waypoints: 1
  });
});

test("the retained app generates Java after connecting and cleans disabled output", async ({
  page
}) => {
  await mount(page, true, true, "Java");
  const generated = (name: string) =>
    page.evaluate(
      async ({ file, name }) => (await import(file)).generatedJavaFile(name),
      { file: fixture, name }
    );
  await expect.poll(() => generated("ChoreoVars.java")).not.toBeNull();
  await expect.poll(() => generated("ChoreoTraj.java")).not.toBeNull();
  await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.codegen.setGenVars(false);
  });
  await expect.poll(() => generated("ChoreoVars.java")).toBeNull();
  await expect.poll(() => generated("ChoreoTraj.java")).not.toBeNull();
});

test("changing Java output folders removes old generated files", async ({
  page
}) => {
  await mount(page, true, true, "Java");
  const generated = (root: string, name: string) =>
    page.evaluate(
      async ({ file, root, name }) =>
        (await import(file)).generatedJavaFileAt(root, name),
      { file: fixture, root, name }
    );
  await expect
    .poll(() => generated("../generated", "ChoreoVars.java"))
    .not.toBeNull();
  await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.codegen.setRoot("src/main/java/frc/robot");
  });
  await expect
    .poll(() => generated("../generated", "ChoreoVars.java"))
    .toBeNull();
  await expect
    .poll(() => generated("../generated", "ChoreoTraj.java"))
    .toBeNull();
  await expect
    .poll(() => generated("src/main/java/frc/robot", "ChoreoVars.java"))
    .not.toBeNull();
  await expect
    .poll(() => generated("src/main/java/frc/robot", "ChoreoTraj.java"))
    .not.toBeNull();
});

test("the retained app reports generated-file cleanup errors", async ({
  page
}) => {
  await mount(page, true, true, "Java");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file)).generatedJavaFile("ChoreoVars.java"),
        fixture
      )
    )
    .not.toBeNull();
  await page.evaluate(async (file) => {
    (await import(file)).setJavaDeletesFail(true);
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.codegen.setGenVars(false);
  }, fixture);
  await expect(
    page.getByText(/Could not delete generated Java files/)
  ).toBeVisible();
});

test("the retained app warns about unsupported code generation settings", async ({
  page
}) => {
  await mount(page, true, true, "C++");
  await expect(page.getByRole("alert")).toContainText(
    "C++ code generation is not supported."
  );
  await page.getByRole("button", { name: "Main Menu" }).click();
  await page.getByText("Document Settings", { exact: true }).click();
  await page.getByRole("tab", { name: "Code Generation" }).click();
  await page
    .getByRole("checkbox", { name: "Generate Variables File" })
    .uncheck();
  await expect
    .poll(() =>
      page.evaluate(
        async () =>
          (await import("/src/document/DocumentManager.ts")).doc.codegen
            .language
      )
    )
    .toBe("Java");
});

test("an in-flight Java write completes before switching project roots", async ({
  page
}) => {
  await mount(page, true, true, "Java");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).generatedJavaWriteCount(),
        fixture
      )
    )
    .toBeGreaterThan(0);
  await page.evaluate(async (file) => {
    const fixture = await import(file);
    const manager = await import("/src/document/DocumentManager.ts");
    fixture.holdJavaWrites();
    void manager
      .genJavaFiles()
      .catch((error: unknown) =>
        Reflect.set(window, "javaWriteError", String(error))
      );
  }, fixture);
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).pendingJavaWriteCount(),
        fixture
      )
    )
    .toBe(1);
  await page.evaluate(async () => {
    const manager = await import("/src/document/DocumentManager.ts");
    void manager.openProject({ dir: "C:\\other", name: "Project.chor" }).then(
      () => Reflect.set(window, "projectTransition", "done"),
      (error: unknown) =>
        Reflect.set(window, "projectTransition", String(error))
    );
  });
  expect(
    await page.evaluate(
      async () =>
        (await import("/src/document/DocumentManager.ts")).projectSession
          .currentLocation?.root
    )
  ).toBe("C:\\project");
  await page.evaluate(
    async (file) => (await import(file)).releaseJavaWrites(),
    fixture
  );
  await expect
    .poll(() => page.evaluate(() => Reflect.get(window, "projectTransition")))
    .toBe("done");
  expect(
    await page.evaluate(() => Reflect.get(window, "javaWriteError"))
  ).toBeUndefined();
  expect(
    await page.evaluate(
      async () =>
        (await import("/src/document/DocumentManager.ts")).projectSession
          .currentLocation?.root
    )
  ).toBe("C:\\other");
});

test("the retained app places waypoints and generates the trajectory", async ({
  page
}) => {
  await mount(page, true, true);
  const field = page.getByRole("img", { name: "Field", exact: true });
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Missing field");
  await field.click({
    position: { x: bounds.width * 0.3, y: bounds.height * 0.7 }
  });
  await field.click({
    position: { x: bounds.width * 0.6, y: bounds.height * 0.7 }
  });
  await expect(
    page.getByRole("button", { name: "Generate Path", exact: true })
  ).toBeEnabled();
  await page
    .getByRole("button", { name: "Generate Path", exact: true })
    .click();
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const { doc } = await import("/src/document/DocumentManager.ts");
        return (
          doc.pathlist.activePath.file.output?.trajectory.samples.length ?? 0
        );
      })
    )
    .toBeGreaterThan(0);
  await page.keyboard.press("Space");
  await expect(
    page.getByRole("button", { name: "Pause Path Animation" })
  ).toBeVisible();
  await page.keyboard.press("Space");
  await expect(
    page.getByRole("button", { name: "Play Path Animation" })
  ).toBeVisible();
});

test("the retained app cancels a running trajectory generation", async ({
  page
}) => {
  await mount(page, true, true);
  const field = page.getByRole("img", { name: "Field", exact: true });
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Missing field");
  await field.click({
    position: { x: bounds.width * 0.3, y: bounds.height * 0.7 }
  });
  await field.click({
    position: { x: bounds.width * 0.6, y: bounds.height * 0.7 }
  });
  await page.evaluate(
    async (file) => (await import(file)).holdGenerators(),
    fixture
  );
  await page
    .getByRole("button", { name: "Generate Path", exact: true })
    .click();
  const cancel = page.getByRole("button", { name: "Cancel Generation" });
  await expect(cancel).toBeEnabled();
  await cancel.click();
  await expect
    .poll(() =>
      page.evaluate(async (file) => (await import(file)).cancelCount(), fixture)
    )
    .toBe(1);
  await expect(cancel).toBeDisabled();
});

test("cancelling a retained batch leaves independent generation running", async ({
  page
}) => {
  await mount(page, true, true);
  const field = page.getByRole("img", { name: "Field", exact: true });
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Missing field");
  await field.click({
    position: { x: bounds.width * 0.3, y: bounds.height * 0.7 }
  });
  await field.click({
    position: { x: bounds.width * 0.6, y: bounds.height * 0.7 }
  });
  await page.evaluate(async (file) => {
    const fixture = await import(file);
    const { doc } = await import("/src/document/DocumentManager.ts");
    for (let i = 0; i < 3; i++) {
      doc.pathlist.duplicatePath(doc.pathlist.activePathUUID);
    }
    fixture.holdGenerators();
  }, fixture);
  await page
    .getByRole("button", { name: "Generate Path", exact: true })
    .click();
  await expect(
    page.getByRole("button", { name: "Cancel Generation" })
  ).toBeEnabled();
  const documentBefore = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    return { revision: doc.revision, history: JSON.stringify(doc.history) };
  });
  await page.getByRole("button", { name: "Generate All", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).generatedTrajectoryNames().length,
        fixture
      )
    )
    .toBe(3);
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
  expect(
    await page.evaluate(async () => {
      const { doc } = await import("/src/document/DocumentManager.ts");
      return { revision: doc.revision, history: JSON.stringify(doc.history) };
    })
  ).toEqual(documentBefore);
  await page.evaluate(
    async (file) => (await import(file)).finishGenerators(),
    fixture
  );
  await expect(
    page.getByRole("button", { name: "Generate Path", exact: true })
  ).toBeEnabled();
});

test("retained batch generation skips fresh trajectories", async ({ page }) => {
  await mount(page, true, true);
  const field = page.getByRole("img", { name: "Field", exact: true });
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Missing field");
  await field.click({
    position: { x: bounds.width * 0.3, y: bounds.height * 0.7 }
  });
  await field.click({
    position: { x: bounds.width * 0.6, y: bounds.height * 0.7 }
  });
  await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.duplicatePath(doc.pathlist.activePathUUID);
  });
  const generatedCount = () =>
    page.evaluate(
      async (file) => (await import(file)).generatedTrajectoryNames().length,
      fixture
    );
  await page.getByRole("button", { name: "Generate All", exact: true }).click();
  await expect.poll(generatedCount).toBe(2);
  await expect(
    page.getByRole("button", { name: "Generate All", exact: true })
  ).toBeVisible();
  await page.getByRole("button", { name: "Generate All Outdated" }).click();
  await expect(
    page.getByRole("button", { name: "Generate All", exact: true })
  ).toBeVisible();
  expect(await generatedCount()).toBe(2);
  await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.activePath.params.waypoints[0].setType(1);
  });
  await page.getByRole("button", { name: "Generate All Outdated" }).click();
  await expect.poll(generatedCount).toBe(3);
  await expect(
    page.getByRole("button", { name: "Generate All", exact: true })
  ).toBeVisible();
});

test("switching projects cancels a retained generation batch", async ({
  page
}) => {
  await mount(page, true, true);
  const field = page.getByRole("img", { name: "Field", exact: true });
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Missing field");
  await field.click({
    position: { x: bounds.width * 0.3, y: bounds.height * 0.7 }
  });
  await field.click({
    position: { x: bounds.width * 0.6, y: bounds.height * 0.7 }
  });
  await page.evaluate(async (file) => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.duplicatePath(doc.pathlist.activePathUUID);
    (await import(file)).holdGenerators();
  }, fixture);
  await page.getByRole("button", { name: "Generate All", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).generatedTrajectoryNames().length,
        fixture
      )
    )
    .toBe(2);
  await page.evaluate(async () => {
    const { openProject } = await import("/src/document/DocumentManager.ts");
    await openProject({ dir: "C:\\other", name: "Project.chor" });
  });
  expect(
    await page.evaluate(
      async (file) => (await import(file)).cancelCount(),
      fixture
    )
  ).toBe(2);
  await expect(
    page.getByRole("button", { name: "Generate All", exact: true })
  ).toBeVisible();
});

test("deleting the last path unmounts the field and autosaves deletion", async ({
  page
}) => {
  const errors: string[] = [];
  page.on("pageerror", (error) => errors.push(error.message));
  await mount(page, true, true);
  await expect(page.locator('input[value="RequestedPath"]')).toBeVisible();
  await page.getByRole("button", { name: "Delete Path" }).click();
  await expect(
    page.getByRole("img", { name: "Field", exact: true })
  ).toHaveCount(0);
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectoryNames(),
        fixture
      )
    )
    .toEqual([]);
  await page.getByRole("button", { name: "Add Path" }).click();
  await expect(
    page.getByRole("img", { name: "Field", exact: true })
  ).toBeVisible();
  await page.evaluate(() => window.dispatchEvent(new Event("zoomIn")));
  expect(errors).toEqual([]);
});

test("a failed trajectory deletion is reported and can be retried", async ({
  page
}) => {
  await mount(page, true, true);
  await expect(page.locator('input[value="RequestedPath"]')).toBeVisible();
  await page.evaluate(async (file) => {
    (await import(file)).setTrajectoryDeletesFail(true);
  }, fixture);
  await page.getByRole("button", { name: "Delete Path" }).click();
  await expect(
    page.getByRole("img", { name: "Field", exact: true })
  ).toHaveCount(0);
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
  await page.evaluate(async (file) => {
    (await import(file)).setTrajectoryDeletesFail(false);
  }, fixture);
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

test("the retained app saves case-only trajectory filename changes", async ({
  page
}) => {
  await mount(page, true, true);
  const name = page.locator('input[value="RequestedPath"]');
  await expect(name).toBeVisible();
  await name.dblclick();
  await name.fill("requested");
  await page.keyboard.press("Enter");
  await expect
    .poll(() =>
      page.evaluate(
        async (file) => (await import(file)).savedTrajectoryNames(),
        fixture
      )
    )
    .toEqual(["requested.traj"]);
});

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

test("retained waypoint targets drag while geometry analysis is pending and undo", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async () => {
    const fixture = await import("/tests/workspaceFixture.tsx");
    fixture.holdGeometryAnalysis();
    await fixture.mountWaypointControls();
  });
  const target = page
    .getByRole("region", { name: "Waypoint test" })
    .locator("#dragTarget1");
  await expect(target).toBeVisible();
  await expect
    .poll(() =>
      page.evaluate(async () =>
        (await import("/tests/workspaceFixture.tsx")).pendingGeometryCount()
      )
    )
    .toBeGreaterThan(0);
  const bounds = await target.boundingBox();
  if (!bounds) throw new Error("Missing waypoint target");
  const x = bounds.x + bounds.width / 2;
  const y = bounds.y + bounds.height / 2;
  await page.mouse.move(x, y);
  await page.mouse.down();
  await page.mouse.move(x + 40, y + 20);
  await page.mouse.up();
  await expect
    .poll(() =>
      page.evaluate(
        async () =>
          (await import("/src/document/DocumentManager.ts")).doc.pathlist
            .activePath.params.waypoints[1].selected
      )
    )
    .toBe(true);
  await page.evaluate(async () =>
    (await import("/tests/workspaceFixture.tsx")).releaseGeometryAnalysis()
  );
  const pose = () =>
    page.evaluate(
      async () =>
        (await import("/src/document/DocumentManager.ts")).doc.pathlist
          .activePath.params.waypoints[1].pose.serialize
    );
  await expect
    .poll(async () => (await pose()).val?.translation.x)
    .toBeCloseTo(1.4);
  expect((await pose()).val?.translation.y).toBeCloseTo(0.2);
  await page.evaluate(async () =>
    (await import("/src/document/DocumentManager.ts")).doc.undo()
  );
  expect((await pose()).val?.translation).toEqual({ x: 1, y: 0 });
});

test("retained waypoint hotkeys edit the selected Pose and support undo", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async () =>
    (await import("/tests/workspaceFixture.tsx")).mountWaypointControls()
  );
  const panel = page.getByRole("region", { name: "Waypoint test" });
  await panel.locator("#dragTarget1").click();
  await expect(
    panel.getByRole("group", { name: "Geometry position" })
  ).toBeVisible();
  await page.keyboard.press("d");
  await page.keyboard.press("d");
  const value = () =>
    page.evaluate(
      async () =>
        (await import("/src/document/DocumentManager.ts")).doc.pathlist
          .activePath.params.waypoints[1].pose.val?.translation.x
    );
  await expect.poll(value).toBeCloseTo(1.2);
  await page.evaluate(async () =>
    (await import("/src/document/DocumentManager.ts")).doc.undo()
  );
  expect(await value()).toBeCloseTo(1.1);
});

test("F copies the selected Pose draft or creates a waypoint at the origin", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async () =>
    (await import("/tests/workspaceFixture.tsx")).mountWaypointControls()
  );
  const panel = page.getByRole("region", { name: "Waypoint test" });
  await panel.locator("#dragTarget1").click();
  await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.activePath.params.waypoints[1].pose.setDraft("unfinished(");
  });
  await page.keyboard.press("f");
  const waypoints = () =>
    page.evaluate(async () =>
      (
        await import("/src/document/DocumentManager.ts")
      ).doc.pathlist.activePath.params.waypoints.map((point) => point.serialize)
    );
  await expect.poll(async () => (await waypoints()).length).toBe(3);
  expect((await waypoints())[2].pose).toEqual({
    exp: "unfinished(",
    val: null
  });
  await page.evaluate(async () =>
    (
      await import("/src/document/DocumentManager.ts")
    ).doc.setSelectedSidebarItem(undefined)
  );
  await page.keyboard.press("f");
  await expect.poll(async () => (await waypoints()).length).toBe(4);
  expect((await waypoints())[3].pose).toEqual({
    exp: "Pose(0 m, 0 m, 0 rad)",
    val: { translation: { x: 0, y: 0 }, rotation: { radians: 0 } }
  });
});

test("retained heading triangle rotates the Pose and locked components stay unchanged", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async () =>
    (await import("/tests/workspaceFixture.tsx")).mountWaypointControls()
  );
  const panel = page.getByRole("region", { name: "Waypoint test" });
  await panel.locator("#dragTarget1").click();
  const heading = panel.getByRole("group", { name: "Geometry heading" });
  await expect(heading).toBeVisible();
  await heading.focus();
  await page.keyboard.press("ArrowRight");
  const value = () =>
    page.evaluate(
      async () =>
        (await import("/src/document/DocumentManager.ts")).doc.pathlist
          .activePath.params.waypoints[1].pose.val?.rotation.radians
    );
  await expect.poll(value).toBeCloseTo(Math.PI / 36);
  await page.evaluate(async () =>
    (await import("/src/document/DocumentManager.ts")).doc.undo()
  );
  expect(await value()).toBe(0);
  await page.evaluate(async () =>
    (
      await import("/src/document/DocumentManager.ts")
    ).doc.pathlist.activePath.params.waypoints[1].setType(3)
  );
  await expect(heading).toBeVisible();
  await expect(heading).toHaveAttribute("aria-disabled", "false");

  await page.evaluate(async () => {
    const fixture = await import("/tests/workspaceFixture.tsx");
    fixture.lockGeometryComponents(true);
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.activePath.params.waypoints[1].pose.setSource(
      "Pose(1 m, 0 m, 0.1 rad)"
    );
  });
  await expect(heading).toHaveAttribute("aria-disabled", "true");
  await heading.dispatchEvent("keydown", { key: "ArrowRight" });
  await expect
    .poll(async () =>
      page.evaluate(
        async () =>
          (await import("/src/document/DocumentManager.ts")).doc.pathlist
            .activePath.params.waypoints[1].pose.exp
      )
    )
    .toBe("Pose(1 m, 0 m, 0.1 rad)");
});

test("waypoints show a dashed placeholder until the configured bumper polygon is available", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async () => {
    const fixture = await import("/tests/workspaceFixture.tsx");
    fixture.holdRobotConfigEvaluation();
    fixture.setRobotBumpers([
      { x: 1, y: 1 },
      { x: 1.5, y: 0 },
      { x: 1, y: -1 },
      { x: -1, y: -1 },
      { x: -1, y: 1 }
    ]);
    await fixture.mountWaypointControls();
  });
  const bumper = page
    .getByRole("region", { name: "Waypoint test" })
    .locator("#waypointGroup1 [data-waypoint-bumpers]");
  await expect(bumper).toHaveAttribute("stroke-dasharray", "6 6");
  const points = await bumper.getAttribute("points");
  const coordinates = points
    ?.split(" ")
    .map((point) => point.split(",").map(Number));
  expect(coordinates).toHaveLength(4);
  expect(coordinates?.[0][0]).toBeCloseTo((34.5 * 0.0254) / 2);
  expect(coordinates?.[2][0]).toBeCloseTo((-34.5 * 0.0254) / 2);
  await page.evaluate(async () =>
    (await import("/tests/workspaceFixture.tsx")).releaseRobotConfigEvaluation()
  );
  await expect(bumper).toHaveAttribute("points", "1,1 1.5,0 1,-1 -1,-1 -1,1");
  await expect(bumper).not.toHaveAttribute("stroke-dasharray", "6 6");
});

test("constraint stores use the toolbar definitions without unsupported controls", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const ui = await import("/src/document/UIData.tsx");
    const stores = await import("/src/document/ConstraintDataStore.tsx");
    const stop = stores.ConstraintDataObjects.StopPoint.create({
      type: "StopPoint"
    });
    return {
      definitions: Object.keys(ui.ConstraintDefinitions),
      stores: Object.keys(stores.ConstraintDataObjects),
      stopType: stop.type
    };
  });
  expect(result.stores).toEqual(result.definitions);
  expect(result.stopType).toBe("StopPoint");
  expect(result.definitions).toContain("MaxLinearVelocity");
  expect(result.definitions).toContain("MaxLinearAcceleration");
  expect(result.definitions).toContain("Heading");
  expect(result.definitions).not.toContain("KeepInCircle");
  expect(result.definitions).not.toContain("KeepOutCircle");
  expect(result.definitions).not.toContain("KeepInRectangle");
  expect(result.definitions).not.toContain("KeepInLane");
});

test("retained path stores preserve nullable time-step expressions and undo", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.addPath("Time step", true);
    const params = doc.pathlist.activePath.params;
    const defaultConstraints = params.serialize.constraints;
    params.targetDt.deserialize({ exp: "unfinished(", val: null });
    const serialized = params.serialize.targetDt;
    params.targetDt.setSource("0.1 s");
    doc.undo();
    return {
      defaultConstraints,
      serialized,
      undone: params.serialize.targetDt
    };
  });
  expect(result.serialized).toEqual({ exp: "unfinished(", val: null });
  expect(result.undone).toEqual(result.serialized);
  expect(result.defaultConstraints).toEqual([
    expect.objectContaining({ from: "first", data: { type: "StopPoint" } }),
    expect.objectContaining({ from: "last", data: { type: "StopPoint" } })
  ]);
});

test("retained paths round-trip current trajectory files and generated output", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.addPath("Loaded", true);
    const path = doc.pathlist.activePath;
    path.addWaypoint();
    path.addWaypoint();
    const file = structuredClone(path.file);
    file.config = {
      driveType: "Differential",
      mass: 50,
      inertia: 6,
      gearing: 6,
      radius: 0.05,
      cof: 1.5,
      differential: { trackwidth: 0.6 },
      bumpers: {
        vertices: [
          { x: 1, y: 1 },
          { x: 1, y: -1 },
          { x: -1, y: 0 }
        ]
      },
      motor: {
        freeSpeed: 600,
        stallTorque: 7,
        kT: 0.02,
        kV: 0.02,
        supplyLimit: 80,
        statorLimit: 60
      }
    };
    file.snapshot = structuredClone(file.params);
    const sample = {
      time: 0,
      pose: {
        translation: { x: 0, y: 0 },
        rotation: { radians: 0 }
      },
      velocity: { vx: 0, vy: 0, omega: 0 },
      acceleration: { ax: 0, ay: 0, alpha: 0 },
      leftVelocity: 0,
      rightVelocity: 0,
      leftAcceleration: 0,
      rightAcceleration: 0
    };
    file.output = {
      sampleType: "Differential",
      waypoints: [0, 1],
      intervals: [1],
      splits: [0],
      trajectory: { samples: [sample, { ...sample, time: 1 }] }
    };
    path.deserializeFile(file, "custom-name.traj");
    const restored = structuredClone(path.file);
    const fileName = path.fileName;
    const empty = { ...file, config: null, snapshot: null, output: null };
    path.deserializeFile(empty, "custom-name.traj");
    return {
      expected: file,
      restored,
      fileName,
      empty: path.file
    };
  });
  expect(result.restored).toEqual(result.expected);
  expect(result.fileName).toBe("custom-name.traj");
  expect(result.empty.config).toBeNull();
  expect(result.empty.snapshot).toBeNull();
  expect(result.empty.output).toBeNull();
});

test("replacing a retained project preserves file identities and rolls back invalid files", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    const { newProject, newTrajectory } =
      await import("/src/document/DocumentFiles.ts");
    const trajectory = newTrajectory("Path in file");
    const last = newTrajectory("Last path");
    const contents = {
      project: newProject("Loaded"),
      variablesSource: "example: Length = 2 m;",
      trajectories: [
        { fileName: "custom.traj", document: trajectory },
        { fileName: "last.traj", document: last }
      ]
    };
    const beforeSession = doc.sessionRevision;
    doc.replace(contents);
    const loaded = structuredClone(doc.contents);
    const active = doc.pathlist.activePathUUID;
    const session = doc.sessionRevision;
    const canUndoAfterLoad = doc.history.canUndo;
    const invalid = structuredClone(contents);
    Object.assign(invalid.trajectories[0].document.params.constraints[0].data, {
      type: "Unsupported"
    });
    let failed = false;
    try {
      doc.replace(invalid);
    } catch {
      failed = true;
    }
    return {
      contents,
      loaded,
      restored: structuredClone(doc.contents),
      active,
      beforeSession,
      session,
      afterFailure: doc.sessionRevision,
      failed,
      canUndoAfterLoad,
      history: JSON.parse(JSON.stringify(doc.history)),
      canUndo: doc.history.canUndo
    };
  });
  expect(result.loaded).toEqual(result.contents);
  expect(result.active).toBe(result.contents.trajectories[1].document.uuid);
  expect(result.session).toBe(result.beforeSession + 1);
  expect(result.failed).toBe(true);
  expect(result.restored).toEqual(result.contents);
  expect(result.afterFailure).toBe(result.session);
  expect(result.canUndoAfterLoad).toBe(false);
  expect(result.history).toEqual({ history: [], undoIdx: 0 });
});

test("applying generated output preserves retained waypoint and marker stores", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    const uuid = doc.pathlist.addPath("Generated", true);
    const path = doc.pathlist.activePath;
    const waypoint = path.addWaypoint();
    path.addWaypoint();
    const marker = path.addEventMarker();
    marker.from.setTarget("last");
    const generated = structuredClone(path.file);
    generated.snapshot = structuredClone(generated.params);
    generated.output = {
      sampleType: "Holonomic",
      waypoints: [0, 5],
      intervals: [1],
      splits: [0],
      trajectory: { samples: [] }
    };
    generated.events[0].from.targetTime = 5;
    doc.history.clear();
    doc.applyGeneratedTrajectory(uuid, generated);
    const applied = {
      waypointRetained: path.params.waypoints[0] === waypoint,
      markerRetained: path.markers[0] === marker,
      targetTime: marker.from.targetTime,
      output: path.file.output
    };
    doc.undo();
    return {
      applied,
      expectedOutput: generated.output,
      undoneOutput: path.file.output,
      undoneTime: marker.from.targetTime
    };
  });
  expect(result.applied).toEqual({
    waypointRetained: true,
    markerRetained: true,
    targetTime: 5,
    output: result.expectedOutput
  });
  expect(result.undoneOutput).toBeNull();
  expect(result.undoneTime).toBeNull();
});

test("the retained animated robot uses the generated configuration", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async (file) => {
    const fixture = await import(file);
    await fixture.mountRetainedRobot();
    fixture.setRobotBumpers([
      { x: 3, y: 3 },
      { x: 3, y: -3 },
      { x: -3, y: 0 }
    ]);
  }, fixture);
  await expect(
    page.locator('[aria-label="Robot preview test"] #robot-preview-bumpers')
  ).toHaveAttribute("points", "1,1 1,-1 -1,-1 -1,1");
});

test("project sessions save and reopen the retained document", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    const { ProjectSession } = await import("/src/document/ProjectSession.ts");
    const { Commands } = await import("/src/document/tauriCommands.ts");
    const { newProject, newTrajectory } =
      await import("/src/document/DocumentFiles.ts");
    const trajectory = newTrajectory("Original");
    const session = new ProjectSession(doc, Commands);
    await session.startNew(
      {
        project: newProject("Session"),
        variablesSource: "a: Length = 1 m;",
        trajectories: [{ fileName: "Original.traj", document: trajectory }]
      },
      true
    );
    await session.saveAs({ root: "C:\\project", fileName: "Session.chor" });
    doc.setVariablesSource("a: Length = 2 m;");
    doc.pathlist.activePath.setName("Renamed");
    await session.save();
    const saved = structuredClone(doc.contents);
    await session.open({ root: "C:\\project", fileName: "Session.chor" });
    const reopened = structuredClone(doc.contents);
    const active = doc.pathlist.activePathUUID;
    const dirty = session.isDirty;
    const other = doc.pathlist.addPath("Other");
    const collision = doc.pathlist.validateName("renamed", other)?.kind;
    doc.pathlist.paths.get(other)!.setName("renamed");
    let duplicateError = "";
    try {
      await session.save();
    } catch (error) {
      duplicateError = String(error);
    }
    return {
      saved,
      reopened,
      active,
      dirty,
      collision,
      duplicateError
    };
  });
  expect(result.reopened).toEqual(result.saved);
  expect(result.reopened.variablesSource).toBe("a: Length = 2 m;");
  expect(result.reopened.trajectories[0].fileName).toBe("Renamed.traj");
  expect(result.active).toBe(result.reopened.trajectories[0].document.uuid);
  expect(result.dirty).toBe(false);
  expect(result.collision).toBe("Exists");
  expect(result.duplicateError).toContain("Duplicate trajectory filename");
});

test("code generation settings preserve current schema options and omitted values", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { CodeGenStore } = await import("/src/document/CodeGenStore.ts");
    const settings = CodeGenStore.create({
      root: null,
      genVars: true,
      genTrajData: true
    });
    const disabled = settings.fileConfig;
    const original = {
      root: "../generated",
      language: "C++" as const,
      namespace: "frc::robot",
      genVars: false,
      genTrajData: true
    };
    settings.deserializeFile(original);
    return { disabled, original, serialized: settings.fileConfig };
  });
  expect(result.disabled).toBeNull();
  expect(result.serialized).toEqual(result.original);
});

test("the retained document owns project metadata and undoable variables source", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    const before = doc.variablesSource;
    const initial = doc.variablesRevision;
    doc.setVariablesSource("length: Length = 2 m;");
    const edited = {
      source: doc.variablesSource,
      revision: doc.variablesRevision
    };
    doc.undo();
    return {
      project: doc.project,
      before,
      edited,
      initial,
      undone: doc.variablesSource,
      undoRevision: doc.variablesRevision
    };
  });
  expect(result.project).toMatchObject({
    uuid: expect.any(String),
    version: 4,
    fieldId: "2026",
    variablesFile: "variables.chex"
  });
  expect(result.edited).toEqual({
    source: "length: Length = 2 m;",
    revision: result.initial + 1
  });
  expect(result.undone).toBe(result.before);
  expect(result.undoRevision).toBe(result.initial + 2);
});

test("the retained variables panel edits the authoritative document and supports undo", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async (file) => {
    await (await import(file)).mountRetainedVariables();
  }, fixture);
  const panel = page.getByRole("complementary", { name: "Variables document" });
  const editor = panel.getByRole("textbox", {
    name: "Variables and robot configuration"
  });
  const before = await editor.innerText();
  await editor.fill("length: Length = 2 m;");
  await expect(editor).toHaveText("length: Length = 2 m;");
  await page.evaluate(async () =>
    (await import("/src/document/DocumentManager.ts")).doc.undo()
  );
  await expect.poll(() => editor.innerText()).toBe(before);
});

test("the retained document round-trips project metadata", async ({ page }) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    const project = {
      uuid: crypto.randomUUID(),
      name: "Loaded project",
      version: 4 as const,
      fieldId: "custom-field",
      variablesFile: "nested/variables.chex",
      config: null,
      codegen: {
        root: "../generated",
        language: "Python" as const,
        namespace: "robot.generated",
        genVars: true,
        genTrajData: false
      }
    };
    doc.deserializeProjectMetadata(project);
    return { original: project, serialized: doc.project };
  });
  expect(result.serialized).toEqual(result.original);
});

test("duplicating a retained path selects the copy and remaps marker identities", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    const originalId = doc.pathlist.addPath("Original", true);
    const original = doc.pathlist.activePath;
    const point = original.addWaypoint();
    const marker = original.addEventMarker();
    marker.from.setTarget({ uuid: point.uuid });
    doc.setSelectedSidebarItem(marker);
    doc.pathlist.duplicatePath(originalId);
    const copy = doc.pathlist.activePath;
    const result = {
      originalId,
      copyId: copy.uuid,
      name: copy.name,
      originalPoint: point.uuid,
      copiedPoint: copy.params.waypoints[0].uuid,
      originalMarker: marker.uuid,
      copiedMarker: copy.markers[0].uuid,
      target: copy.markers[0].from.target,
      selected: doc.selectedSidebarItem?.uuid
    };
    doc.undo();
    return {
      ...result,
      copyExistsAfterUndo: doc.pathlist.paths.has(result.copyId)
    };
  });
  expect(result.copyId).not.toBe(result.originalId);
  expect(result.name).toBe("Original_copy1");
  expect(result.copiedPoint).not.toBe(result.originalPoint);
  expect(result.copiedMarker).not.toBe(result.originalMarker);
  expect(result.target).toEqual({ uuid: result.copiedPoint });
  expect(result.selected).toBeUndefined();
  expect(result.copyExistsAfterUndo).toBe(false);
});

test("generation accepts equivalent snapshots and rejects in-place changes", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { GenerationController } =
      await import("/src/document/GenerationController.ts");
    const { newProject, newTrajectory } =
      await import("/src/document/DocumentFiles.ts");
    const config = {
      driveType: "Differential" as const,
      mass: 50,
      inertia: 6,
      gearing: 6,
      radius: 0.05,
      cof: 1,
      differential: { trackwidth: 0.6 },
      bumpers: { vertices: [] },
      motor: {
        freeSpeed: 600,
        stallTorque: 7,
        kT: 0.02,
        kV: 0.02,
        supplyLimit: 80,
        statorLimit: 60
      }
    };
    async function run(change: boolean) {
      let trajectory = newTrajectory("Test");
      trajectory.params.waypoints = [0, 1].map((x) => ({
        uuid: crypto.randomUUID(),
        pose: {
          exp: `Pose(${x} m, 0 m, 0 rad)`,
          val: { translation: { x, y: 0 }, rotation: { radians: 0 } }
        },
        intervals: 10,
        overrideIntervals: false,
        split: false,
        fixTranslation: true,
        fixHeading: true
      }));
      const project = newProject("Project");
      let releaseMotion: (() => void) | undefined;
      let signalMotion: (() => void) | undefined;
      const motionStarted = new Promise<void>((resolve) => {
        signalMotion = resolve;
      });
      const document = {
        sessionRevision: 0,
        variablesRevision: 0,
        project,
        trajectories: {
          get: () => ({ document: structuredClone(trajectory) })
        },
        applyGeneratedTrajectory: (_uuid: string, value: typeof trajectory) => {
          trajectory = value;
        }
      };
      const controller = new GenerationController(
        document,
        {
          evaluateGeneration: async (value) => ({ config, trajectory: value }),
          evaluateMotion: async (value) => {
            signalMotion?.();
            await new Promise<void>((resolve) => {
              releaseMotion = resolve;
            });
            return { config, trajectory: value };
          }
        },
        {
          listen: async () => () => {},
          generate: async (_project, value) => ({
            ...value,
            config,
            snapshot: value.params,
            output: {
              sampleType: "Differential" as const,
              waypoints: [0, 1],
              intervals: [10],
              splits: [],
              trajectory: { samples: [] }
            }
          }),
          cancel: async () => {}
        },
        () => true
      );
      const running = controller.generate(trajectory.uuid, () => {});
      await motionStarted;
      if (change) trajectory.name = "Changed";
      releaseMotion?.();
      try {
        await running;
        return "generated";
      } catch (error) {
        return error instanceof Error ? error.message : String(error);
      }
    }
    return { unchanged: await run(false), changed: await run(true) };
  });
  expect(result.unchanged).toBe("generated");
  expect(result.changed).toBe(
    "The project changed while checking generated output"
  );
});

test("generation commits into retained stores and rejects stale edits", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    const { GenerationController } =
      await import("/src/document/GenerationController.ts");
    const uuid = doc.pathlist.addPath("Controller", true);
    const path = doc.pathlist.activePath;
    const waypoint = path.addWaypoint();
    path.addWaypoint();
    const config = {
      driveType: "Differential" as const,
      mass: 50,
      inertia: 6,
      gearing: 6,
      radius: 0.05,
      cof: 1,
      differential: { trackwidth: 0.6 },
      bumpers: { vertices: [] },
      motor: {
        freeSpeed: 600,
        stallTorque: 7,
        kT: 0.02,
        kV: 0.02,
        supplyLimit: 80,
        statorLimit: 60
      }
    };
    let release: (() => void) | undefined;
    let started: (() => void) | undefined;
    let hold = false;
    const controller = new GenerationController(
      doc,
      {
        evaluateGeneration: async (trajectory) => ({ config, trajectory }),
        evaluateMotion: async (trajectory) => {
          if (hold) {
            started?.();
            await new Promise<void>((resolve) => {
              release = resolve;
            });
          }
          return { config, trajectory };
        }
      },
      {
        listen: async () => () => {},
        generate: async (_project, trajectory) => ({
          ...trajectory,
          config,
          snapshot: trajectory.params,
          output: {
            sampleType: "Differential" as const,
            waypoints: [0, 1],
            intervals: [10],
            splits: [],
            trajectory: { samples: [] }
          }
        }),
        cancel: async () => {}
      },
      () => true
    );
    await controller.generate(uuid, () => {});
    const preserved = path.params.waypoints[0] === waypoint;
    const configSaved = path.generatedConfig;
    hold = true;
    const motionStarted = new Promise<void>((resolve) => {
      started = resolve;
    });
    const running = controller.generate(uuid, () => {});
    await motionStarted;
    waypoint.pose.setSource("Pose(2 m, 0 m, 0 rad)");
    release?.();
    let staleError = "";
    try {
      await running;
    } catch (error) {
      staleError = String(error);
    }
    return { preserved, configSaved, config, staleError };
  });
  expect(result.preserved).toBe(true);
  expect(result.configSaved).toEqual(result.config);
  expect(result.staleError).toContain(
    "The project changed while checking generated output"
  );
});

test("the retained generation action uses the native expression pipeline", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async (file) => {
    await (await import(file)).mountRetainedGeneration();
  }, fixture);
  await expect(page.getByTestId("retained-generation-ready")).toHaveText(
    "true"
  );
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    const path = doc.pathlist.activePath;
    const first = path.params.waypoints[0];
    await doc.generatePath(path.uuid);
    return {
      retained: first === path.params.waypoints[0],
      output: path.file.output,
      config: path.file.config,
      generating: path.ui.generating
    };
  });
  expect(result.retained).toBe(true);
  expect(result.output?.trajectory.samples).toHaveLength(11);
  expect(result.config?.driveType).toBe("Swerve");
  expect(result.generating).toBe(false);
  await expect
    .poll(async () =>
      page.evaluate(
        async () =>
          (await import("/src/document/DocumentManager.ts")).doc.pathlist
            .activePath.ui.upToDate
      )
    )
    .toBe(true);
  await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.activePath.params.waypoints[0].setType(1);
  });
  await expect
    .poll(async () =>
      page.evaluate(
        async () =>
          (await import("/src/document/DocumentManager.ts")).doc.pathlist
            .activePath.ui.upToDate
      )
    )
    .toBe(false);
});

test("the retained generation action cancels native generation", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async (file) => {
    const fixture = await import(file);
    fixture.holdGenerators();
    await fixture.mountRetainedGeneration();
  }, fixture);
  await expect(page.getByTestId("retained-generation-ready")).toHaveText(
    "true"
  );
  await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    const path = doc.pathlist.activePath;
    void doc.generatePath(path.uuid).catch((error: unknown) => {
      Reflect.set(window, "retainedGenerationError", String(error));
    });
  });
  await expect
    .poll(async () =>
      page.evaluate(
        async () =>
          (await import("/src/document/DocumentManager.ts")).doc.pathlist
            .activePath.ui.generating
      )
    )
    .toBe(true);
  await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    const { cancelTrajectoryGeneration } =
      await import("/src/document/GenerationIntegration.tsx");
    await cancelTrajectoryGeneration(doc.pathlist.activePathUUID);
  });
  await expect
    .poll(() =>
      page.evaluate(async (file) => (await import(file)).cancelCount(), fixture)
    )
    .toBe(1);
  await expect
    .poll(() =>
      page.evaluate(() => Reflect.get(window, "retainedGenerationError"))
    )
    .toContain("cancelled");
  await expect
    .poll(async () =>
      page.evaluate(
        async () =>
          (await import("/src/document/DocumentManager.ts")).doc.pathlist
            .activePath.ui.generating
      )
    )
    .toBe(false);
});

test("constraint stores round-trip current expression shapes and undo", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.addPath("Constraints", true);
    const path = doc.pathlist.activePath;
    const pointAt = path.params.addConstraint(
      "PointAt",
      true,
      "first",
      "last",
      {
        target: { exp: "unfinished(", val: null },
        heading: { exp: "Rotation(1 rad)", val: { radians: 1 } },
        tolerance: { exp: "bad(", val: null }
      }
    );
    if (!pointAt) throw new Error("Missing constraint");
    const serialized = pointAt.data.serialize;
    const target = pointAt.data.getProperty("target");
    target.setSource("Translation(2 m, 3 m)");
    doc.undo();
    const undone = pointAt.data.serialize;
    const heading = path.params.addConstraint("Heading", true, "first");
    if (!heading) throw new Error("Missing heading constraint");
    const linear = path.params.addConstraint(
      "MaxLinearAcceleration",
      true,
      "first",
      undefined,
      { max: { exp: "invalid(", val: null } }
    );
    if (!linear) throw new Error("Missing linear constraint");
    return {
      serialized,
      undone,
      heading: heading.data.serialize,
      linear: linear.data.serialize
    };
  });
  expect(result.serialized).toEqual({
    type: "PointAt",
    target: { exp: "unfinished(", val: null },
    heading: { exp: "Rotation(1 rad)", val: { radians: 1 } },
    tolerance: { exp: "bad(", val: null }
  });
  expect(result.undone).toEqual(result.serialized);
  expect(result.heading).toEqual({
    type: "Heading",
    heading: { exp: "Rotation(0 rad)", val: { radians: 0 } },
    tolerance: { exp: "1 deg", val: Math.PI / 180 }
  });
  expect(result.linear).toEqual({
    type: "MaxLinearAcceleration",
    max: { exp: "invalid(", val: null }
  });
});

test("constraint controls edit geometry expressions through the existing stores", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async () =>
    (await import("/tests/workspaceFixture.tsx")).mountConstraintControls(
      "PointAt"
    )
  );
  const panel = page.getByRole("region", { name: "Constraint test" });
  const target = panel.getByRole("textbox", { name: "Target" });
  const position = panel.getByRole("group", { name: "Geometry position" });
  await expect(position).toBeVisible();
  await target.fill("unfinished(");
  await expect(position).toHaveCount(0);
  await target.press("Escape");
  await expect(position).toBeVisible();
  await position.focus();
  await position.press("ArrowRight");
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const { doc } = await import("/src/document/DocumentManager.ts");
        return doc.pathlist.activePath.params.constraints.find(
          (item) => item.data.type === "PointAt"
        )?.data.serialize;
      })
    )
    .toMatchObject({
      type: "PointAt",
      target: {
        exp: "Translation(0.1 m, 0 m)",
        val: { x: 0.1, y: 0 }
      }
    });
  await page.evaluate(async () =>
    (await import("/src/document/DocumentManager.ts")).doc.undo()
  );
  await expect(target).toHaveText("Translation(0 m, 0 m)");
});

test("event markers select and serialize without nested commands", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.addPath("Events", true);
    const marker = doc.pathlist.activePath.addEventMarker();
    doc.setSelectedSidebarItem(marker);
    marker.setEnabled(false);
    const disabled = marker.serialize;
    doc.undo();
    return {
      selected: doc.isSidebarMarkerSelected,
      disabled,
      enabledAfterUndo: marker.enabled
    };
  });
  expect(result.selected).toBe(true);
  expect(result.disabled).toMatchObject({
    uuid: expect.any(String),
    name: "Marker",
    enabled: false,
    from: { target: "first", targetTime: null }
  });
  expect(result.disabled).not.toHaveProperty("event");
  expect(result.enabledAfterUndo).toBe(true);
});

test("event marker offsets preserve drafts, nullable caches and undo", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.addPath("Offsets", true);
    const marker = doc.pathlist.activePath.addEventMarker({
      uuid: crypto.randomUUID(),
      name: "Draft",
      enabled: true,
      from: {
        target: "first",
        targetTime: 3,
        offset: { exp: "(", val: null }
      }
    });
    const initial = marker.serialize.from;
    const initialTimestamp = marker.from.timestamp;
    marker.from.offset.setSource("2 s");
    marker.from.cacheOffset("(", 10);
    const afterStaleResult = marker.from.offset.val;
    marker.from.cacheOffset("2 s", 2);
    const evaluated = marker.serialize.from;
    const evaluatedTimestamp = marker.from.timestamp;
    doc.undo();
    return {
      initial,
      initialTimestamp,
      afterStaleResult,
      evaluated,
      evaluatedTimestamp,
      undoneSource: marker.from.offset.exp
    };
  });
  expect(result.initial.offset).toEqual({ exp: "(", val: null });
  expect(result.initialTimestamp).toBeUndefined();
  expect(result.afterStaleResult).toBeNull();
  expect(result.evaluated.offset).toEqual({ exp: "2 s", val: 2 });
  expect(result.evaluatedTimestamp).toBe(5);
  expect(result.undoneSource).toBe("(");
});

test("event marker editor evaluates offsets without applying stale results", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async () =>
    (await import("/tests/workspaceFixture.tsx")).mountMarkerControls()
  );
  const marker = page.getByRole("region", { name: "Marker test" });
  const offset = marker.getByRole("textbox", { name: "Offset" });
  await expect(offset).toHaveText("1 s");
  await expect
    .poll(() =>
      page.evaluate(async () =>
        (await import("/tests/workspaceFixture.tsx")).pendingAnalysisCount(
          "1 s"
        )
      )
    )
    .toBeGreaterThan(0);
  await offset.fill("2 s");
  await offset.press("Enter");
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const { doc } = await import("/src/document/DocumentManager.ts");
        return doc.pathlist.activePath.markers[0].from.offset.serialize;
      })
    )
    .toEqual({ exp: "2 s", val: 2 });
  await page.evaluate(async () =>
    (await import("/tests/workspaceFixture.tsx")).releaseAnalysis("1 s")
  );
  await expect
    .poll(() =>
      page.evaluate(async () => {
        const { doc } = await import("/src/document/DocumentManager.ts");
        return doc.pathlist.activePath.markers[0].from.timestamp;
      })
    )
    .toBe(5);
});

test("event marker name editing validates, trims, and undoes as one change", async ({
  page
}) => {
  await mount(page);
  await page.evaluate(async () =>
    (await import("/tests/workspaceFixture.tsx")).mountMarkerControls()
  );
  const marker = page.getByRole("region", { name: "Marker test" });
  const name = marker.getByRole("textbox", { name: "Name" });
  await name.fill("   ");
  await name.press("Enter");
  await expect(name).toHaveValue("Preview");
  await name.fill("  Start event  ");
  await name.press("Enter");
  await expect(name).toHaveValue("Start event");
  await page.evaluate(async () =>
    (await import("/src/document/DocumentManager.ts")).doc.undo()
  );
  await expect(name).toHaveValue("Preview");
});

test("event marker anchors follow current waypoints and generated snapshots", async ({
  page
}) => {
  await mount(page);
  const result = await page.evaluate(async () => {
    const { doc } = await import("/src/document/DocumentManager.ts");
    doc.pathlist.addPath("Anchors", true);
    const path = doc.pathlist.activePath;
    path.addWaypoint();
    const second = path.addWaypoint();
    doc.history.withoutUndo(() => {
      path.setSnapshot(path.params.serialize);
      path.trajectory.setWaypoints([0, 5]);
    });
    const marker = path.addEventMarker();
    marker.from.setTarget("last");
    const last = marker.from.targetTime;
    path.params.reorderWaypoint(0, 1);
    const reordered = marker.from.targetTime;
    doc.undo();
    const undoReorder = marker.from.targetTime;
    marker.from.setTarget({ uuid: second.uuid });
    path.params.deleteWaypoint(second.uuid);
    return {
      last,
      reordered,
      undoReorder,
      deleted: marker.from.targetTime
    };
  });
  expect(result).toEqual({ last: 5, reordered: 0, undoReorder: 5, deleted: 5 });
});

test("filters and sorts paths without changing project order", async ({
  page
}) => {
  await mount(page, false, true);
  await page.getByRole("button", { name: "Add Path" }).click();
  await page.getByRole("button", { name: "Add Path" }).click();
  const paths = page.getByRole("region", { name: "Paths" });
  const name = paths.getByRole("textbox").nth(2);
  await name.dblclick();
  await name.fill("Alpha");
  await page.keyboard.press("Enter");
  const names = () =>
    paths
      .locator("input")
      .evaluateAll((inputs) =>
        inputs.map((input) => (input as HTMLInputElement).value)
      );
  await expect.poll(names).toEqual(["NewPath", "NewPath_copy1", "Alpha"]);
  await page.getByRole("button", { name: "Sort paths alphabetically" }).click();
  await expect.poll(names).toEqual(["Alpha", "NewPath", "NewPath_copy1"]);

  const search = page.getByPlaceholder("Search paths...");
  await search.fill("copy1");
  await expect.poll(names).toEqual(["NewPath_copy1"]);
  await page.getByRole("button", { name: "Enable regex search" }).click();
  await search.fill("^(Alpha|NewPath)$");
  await expect.poll(names).toEqual(["Alpha", "NewPath"]);
  await search.fill("[");
  await expect(page.getByText("Invalid regular expression")).toBeVisible();
  await page.getByRole("button", { name: "Clear path search" }).click();
  await page.getByRole("button", { name: "Sort paths alphabetically" }).click();
  await expect.poll(names).toEqual(["NewPath", "NewPath_copy1", "Alpha"]);
});

test("resizes the sidebar within its supported bounds", async ({ page }) => {
  await mount(page, false, true);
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
  await mount(page, false, true);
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
  await mount(page, false, true);
  const field = await addWaypoints(page, 2);
  await field.locator("#dragTarget0").click();
  const intervals = page.getByRole("textbox", { name: "Intervals" });
  const override = page.getByRole("checkbox", { name: "Intervals override" });
  await expect(intervals).toHaveValue("");
  await override.check();
  await expect(intervals).toHaveValue("10");
  await intervals.fill("14");
  await intervals.press("Enter");
  await override.uncheck();
  await expect(intervals).toHaveValue("");
  await page
    .getByRole("button", { name: "Generate Path", exact: true })
    .click();
  await expect(intervals).toHaveValue("10");
  await override.check();
  await expect(intervals).toHaveValue("14");
  await override.uncheck();
  await expect(intervals).toHaveValue("10");
  await page.getByRole("button", { name: "Save Project", exact: true }).click();
  await expect
    .poll(() =>
      page.evaluate(
        async (file) =>
          (await import(file)).savedTrajectory()?.params.waypoints[0].intervals,
        fixture
      )
    )
    .toBe(14);
  await page.getByRole("button", { name: "Delete Waypoint" }).nth(1).click();
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Missing field");
  await field.click({
    position: { x: bounds.width * 0.7, y: bounds.height * 0.7 }
  });
  await field.locator("#dragTarget0").click();
  await expect(intervals).toHaveValue("");
});

test("restores menu diagnostics, inline rename and path dt", async ({
  page
}) => {
  await mount(page, true, true);
  const name = page.locator('input[value="RequestedPath"]');
  await expect(name).toBeVisible();
  await name.dblclick();
  await name.fill("Renamed");
  await page.keyboard.press("Enter");
  await expect(page.locator('input[value="Renamed"]')).toBeVisible();
  await page.getByRole("button", { name: "Path Config" }).click();
  const dt = page.getByRole("textbox", { name: "dt", exact: true });
  await dt.fill("0.1 s");
  await dt.press("Enter");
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
  await mount(page, false, true);
  const field = await addWaypoints(page, 3);
  await page.getByRole("button", { name: "Point At", exact: true }).click();
  for (const [layer, index] of [
    ["first", 0],
    ["second", 1]
  ] as const) {
    const circle = field
      .locator(`#range-circles-add-${layer}-circles circle`)
      .nth(index);
    await expect(circle).toBeVisible();
    const box = await circle.boundingBox();
    if (!box) throw new Error("Missing constraint target");
    await page.mouse.click(box.x + box.width / 2, box.y + box.height / 2);
  }
  await page
    .getByRole("button", { name: "Pose Waypoint", exact: true })
    .click();
  const position = field.getByRole("group", { name: "Geometry position" });
  await expect(position).toBeVisible();
  await position.focus();
  await position.press("ArrowRight");
  await page.getByRole("button", { name: "Save Project", exact: true }).click();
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
  await page.getByRole("button", { name: "View Layers" }).click();
  await page.getByRole("button", { name: "Focus", exact: true }).click();
  const start = page.getByRole("slider", { name: "Visible waypoint start" });
  await start.focus();
  await start.press("ArrowRight");
  await expect(field.locator("[data-waypoint-appearance]")).toHaveCount(2);
});

test("restores waypoint hotkeys and field context actions", async ({
  page
}) => {
  await mount(page, false, true);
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
  const second = page.getByRole("button", { name: /Empty Waypoint 2/ });
  await expect(
    second.locator('[data-testid="PriorityHighIcon"]')
  ).toBeVisible();
  await page.getByRole("button", { name: /Pose Waypoint 1/ }).click();
  await second.hover();
  await expect(field.locator("#dragTarget1")).toHaveAttribute(
    "stroke",
    "white"
  );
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
    page.getByRole("button", { name: /Pose Waypoint 3/ })
  ).toBeVisible();
  const bounds = await field.boundingBox();
  if (!bounds) throw new Error("Field has no bounds");
  await field.click({
    button: "right",
    position: { x: bounds.width * 0.7, y: bounds.height * 0.35 }
  });
  await page
    .locator(".MuiPopover-root")
    .getByRole("button", { name: "Translation Waypoint" })
    .click();
  await expect(
    page.getByRole("button", { name: /Translation Waypoint 4/ })
  ).toBeVisible();
});

test("folder chooser applies Java settings without an Apply button", async ({
  page
}) => {
  await mount(page, true, true);
  await expect(page.locator('input[value="RequestedPath"]')).toBeVisible();
  await page.getByRole("button", { name: "Main Menu" }).click();
  await page.getByText("Document Settings", { exact: true }).click();
  await page.getByRole("tab", { name: "Code Generation" }).click();
  await page
    .getByRole("button", { name: "Choose Folder for Generated Files" })
    .click();
  await expect(
    page.getByText("Current Folder: src/main/java/frc/robot")
  ).toBeVisible();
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
});

test("playback wraps instead of stopping at the end", async ({ page }) => {
  await mount(page, false, true);
  await addWaypoints(page, 2);
  await page
    .getByRole("button", { name: "Generate Path", exact: true })
    .click();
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
  await mount(page, false, true);
  const field = await addWaypoints(page, 2);
  await page
    .getByRole("button", { name: "Generate Path", exact: true })
    .click();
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
  await page.getByRole("button", { name: "Max Linear Velocity" }).click();
  const placement = field.locator("#range-circles-add-first-circles");
  await expect(placement).toBeVisible();
  expect(
    await robot.evaluate((element) =>
      Boolean(
        element.compareDocumentPosition(
          document.querySelector("#range-circles-add-first-circles")!
        ) & Node.DOCUMENT_POSITION_PRECEDING
      )
    )
  ).toBe(true);
  for (const [layer, index] of [
    ["first", 0],
    ["second", 1]
  ] as const) {
    const circle = field
      .locator(`#range-circles-add-${layer}-circles circle`)
      .nth(index);
    await expect(circle).toBeVisible();
    const box = await circle.boundingBox();
    if (!box) throw new Error("Missing constraint target");
    await page.mouse.click(box.x + box.width / 2, box.y + box.height / 2);
  }
  await expect(
    page.getByRole("textbox", { name: "Max Velocity" })
  ).toBeVisible();
  await page.getByRole("button", { name: "View Layers" }).click();
  await page.getByRole("button", { name: "Flipped Trajectory" }).click();
  const flippedRobot = field.locator("#flippedRobot");
  await expect(flippedRobot).toHaveAttribute("transform", "rotate(180)");
  await expect(flippedRobot.locator('use[href="#toFlipRobot"]')).toBeVisible();
  await page.getByRole("button", { name: "Trajectory", exact: true }).click();
  await expect(robot).toHaveCount(0);
});
