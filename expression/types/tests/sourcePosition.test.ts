import assert from "node:assert/strict";
import { test } from "node:test";
import { utf8ByteOffsetToUtf16 } from "../src/index.ts";

test("native byte ranges map to UTF-16 editor positions", () => {
  const source = "aé😀z";
  assert.equal(utf8ByteOffsetToUtf16(source, 0), 0);
  assert.equal(utf8ByteOffsetToUtf16(source, 1), 1);
  assert.equal(utf8ByteOffsetToUtf16(source, 3), 2);
  assert.equal(utf8ByteOffsetToUtf16(source, 7), 4);
  assert.equal(utf8ByteOffsetToUtf16(source, 8), 5);
  for (const offset of [-1, 2, 4, 6, 9, 1.5]) {
    assert.equal(utf8ByteOffsetToUtf16(source, offset), undefined);
  }
});
