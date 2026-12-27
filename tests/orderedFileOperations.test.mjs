import assert from "node:assert/strict";
import { test } from "node:test";
import { OrderedFileOperations } from "../src/document/orderedFileOperations.ts";

test("waits for writes before dispatching later writes and root changes", async () => {
  const queue = new OrderedFileOperations();
  const calls = [];
  let release;
  const firstWrite = queue.run(async () => {
    calls.push("start first write");
    await new Promise((resolve) => {
      release = resolve;
    });
    calls.push("finish first write");
  });
  const secondWrite = queue.run(async () => {
    calls.push("second write");
  });
  const switchRoot = queue.changeRoot(async () => {
    calls.push("switch root");
  });
  await Promise.resolve();
  assert.deepEqual(calls, ["start first write"]);
  release();
  await Promise.all([firstWrite, secondWrite, switchRoot]);
  assert.deepEqual(calls, [
    "start first write",
    "finish first write",
    "second write",
    "switch root"
  ]);
});

test("reports a failed write and permits a later retry", async () => {
  const queue = new OrderedFileOperations();
  const failure = new Error("locked");
  const failed = queue.run(async () => {
    throw failure;
  });
  const retry = queue.run(async () => "saved");
  await assert.rejects(failed, (error) => error === failure);
  assert.equal(await retry, "saved");
});

test("captures write contents before an earlier operation finishes", async () => {
  const queue = new OrderedFileOperations();
  let release;
  const barrier = queue.run(
    () =>
      new Promise((resolve) => {
        release = resolve;
      })
  );
  const document = { params: { value: 1 } };
  let saved;
  const write = queue.write("project", document, async (snapshot) => {
    saved = snapshot;
  });
  document.params.value = 2;
  await Promise.resolve();
  release();
  await Promise.all([barrier, write]);
  assert.deepEqual(saved, { params: { value: 1 } });
});

test("blocks root changes after failed writes until each file is saved", async () => {
  const queue = new OrderedFileOperations();
  const failure = new Error("locked");
  const failed = queue.write("trajectory:a", {}, async () => {
    throw failure;
  });
  const unrelated = queue.write("trajectory:b", {}, async () => {});
  let changed = false;
  const switchRoot = queue.changeRoot(async () => {
    changed = true;
  });
  await assert.rejects(failed, (error) => error === failure);
  await unrelated;
  await assert.rejects(switchRoot, (error) => {
    assert.ok(error instanceof AggregateError);
    assert.match(error.message, /trajectory:a/);
    assert.deepEqual(error.errors, [failure]);
    return true;
  });
  assert.equal(changed, false);

  await queue.write("trajectory:a", {}, async () => {});
  await queue.changeRoot(async () => {
    changed = true;
  });
  assert.equal(changed, true);
});

test("a successful queued retry permits a later root change", async () => {
  const queue = new OrderedFileOperations();
  const failed = queue.write("project", {}, async () => {
    throw new Error("locked");
  });
  const retry = queue.write("project", {}, async () => {});
  let changed = false;
  const switchRoot = queue.changeRoot(async () => {
    changed = true;
  });
  await assert.rejects(failed);
  await Promise.all([retry, switchRoot]);
  assert.equal(changed, true);
});

test("retrying one file does not clear another file's failure", async () => {
  const queue = new OrderedFileOperations();
  const first = queue.write("project", {}, async () => {
    throw new Error("project locked");
  });
  const second = queue.write("variables", "", async () => {
    throw new Error("variables locked");
  });
  await Promise.all([assert.rejects(first), assert.rejects(second)]);
  await queue.write("project", {}, async () => {});
  await assert.rejects(
    queue.changeRoot(async () => {
      assert.fail("root must not change");
    }),
    /variables/
  );
  await queue.write("variables", "", async () => {});
  await queue.changeRoot(async () => {});
});

test("only a successful removal clears a failed write for that file", async () => {
  const queue = new OrderedFileOperations();
  await assert.rejects(
    queue.write("trajectory:a", {}, async () => {
      throw new Error("write failed");
    })
  );
  await assert.rejects(
    queue.remove("trajectory:a", async () => {
      throw new Error("delete failed");
    })
  );
  await assert.rejects(
    queue.changeRoot(async () => {}),
    /trajectory:a/
  );
  await queue.remove("trajectory:a", async () => {});
  await queue.changeRoot(async () => {});
});

test("a stale project guard prevents a write without blocking later switches", async () => {
  const queue = new OrderedFileOperations();
  let root = "old";
  const switchRoot = queue.changeRoot(async () => {
    root = "new";
  });
  let wrote = false;
  const staleWrite = queue.write(
    "trajectory",
    {},
    async () => {
      wrote = true;
    },
    async () => {
      if (root !== "old") throw new Error("project changed");
    }
  );
  await switchRoot;
  await assert.rejects(staleWrite, /project changed/);
  assert.equal(wrote, false);
  await queue.changeRoot(async () => {});
});

test("a stale removal does not clear an existing save failure", async () => {
  const queue = new OrderedFileOperations();
  await assert.rejects(
    queue.write("trajectory", {}, async () => {
      throw new Error("locked");
    })
  );
  let removed = false;
  await assert.rejects(
    queue.remove(
      "trajectory",
      async () => {
        removed = true;
      },
      async () => {
        throw new Error("project changed");
      }
    ),
    /project changed/
  );
  assert.equal(removed, false);
  await assert.rejects(
    queue.changeRoot(async () => {}),
    /trajectory/
  );
});

test("a same-directory project change rejects queued stale writes and removals", async () => {
  const queue = new OrderedFileOperations();
  let release;
  const switchProject = queue.changeRoot(
    () =>
      new Promise((resolve) => {
        release = resolve;
      })
  );
  const writes = [];
  const staleWrite = queue.write("trajectory", {}, async () => {
    writes.push("stale");
  });
  const staleRemoval = queue.remove("trajectory", async () => {
    writes.push("removed");
  });
  await Promise.resolve();
  release();
  await switchProject;
  await assert.rejects(staleWrite, /project changed/);
  await assert.rejects(staleRemoval, /project changed/);
  await queue.write("trajectory", {}, async () => {
    writes.push("current");
  });
  assert.deepEqual(writes, ["current"]);
});

test("a failed root change does not invalidate the current project", async () => {
  const queue = new OrderedFileOperations();
  const failedSwitch = queue.changeRoot(async () => {
    throw new Error("root unavailable");
  });
  let wrote = false;
  const write = queue.write("trajectory", {}, async () => {
    wrote = true;
  });
  await assert.rejects(failedSwitch, /root unavailable/);
  await write;
  assert.equal(wrote, true);
});

test("a same-directory project change rejects queued reads or file creation", async () => {
  const queue = new OrderedFileOperations();
  const change = queue.changeRoot(async () => {});
  let ran = false;
  const stale = queue.runInProject(async () => {
    ran = true;
  });
  await change;
  await assert.rejects(stale, /project changed/);
  assert.equal(ran, false);
  await queue.runInProject(async () => {
    ran = true;
  });
  assert.equal(ran, true);
});
