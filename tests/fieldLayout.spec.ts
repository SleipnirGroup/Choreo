import { readFile } from "node:fs/promises";
import { expect, test } from "@playwright/test";
import {
  allianceFlipTransform,
  fieldImageTransform,
  fieldViewBox
} from "../src/components/field/svg/fieldLayout";
import {
  FIELD_LENGTH,
  FIELD_WIDTH
} from "../src/components/field/svg/fields/FieldDimensions";

test("field artwork, pointer coordinates, and alliance preview share a centered frame", async ({
  page
}) => {
  const image = await readFile(
    new URL(
      "../src/components/field/svg/fields/FieldImage2026.svg",
      import.meta.url
    ),
    "utf8"
  );
  await page.setContent(`
    <svg width="1200" height="620" viewBox="${fieldViewBox}">
      <g id="frame" transform="matrix(1.7 0 0 -1.7 1.25 -0.75)">
        <g transform="${fieldImageTransform}">${image}</g>
        <g id="flipped" transform="${allianceFlipTransform}"></g>
      </g>
    </svg>
  `);

  const coordinates = await page.evaluate(
    ({ length, width }) => {
      const frame = document.querySelector<SVGGElement>("#frame")!;
      const field = document.querySelector<SVGGElement>("#field")!;
      const flipped = document.querySelector<SVGGElement>("#flipped")!;
      const frameMatrix = frame.getScreenCTM()!;
      const imageMatrix = frameMatrix.inverse().multiply(field.getScreenCTM()!);
      const flipMatrix = frameMatrix
        .inverse()
        .multiply(flipped.getScreenCTM()!);
      const point = (matrix: DOMMatrix, x: number, y: number) => {
        const result = new DOMPoint(x, y).matrixTransform(matrix);
        return [result.x, result.y];
      };
      const screen = new DOMPoint(2, -1).matrixTransform(frameMatrix);
      return {
        blueCorner: point(imageMatrix, 0, 0),
        redCorner: point(imageMatrix, length, width),
        center: point(imageMatrix, length / 2, width / 2),
        blueLine: point(imageMatrix, 4.003326, width / 2),
        flipped: point(flipMatrix, 2, -1),
        pointer: point(frameMatrix.inverse(), screen.x, screen.y)
      };
    },
    { length: FIELD_LENGTH, width: FIELD_WIDTH }
  );

  const closeTo = (actual: number[], expected: number[]) => {
    expect(actual[0]).toBeCloseTo(expected[0], 5);
    expect(actual[1]).toBeCloseTo(expected[1], 5);
  };
  closeTo(coordinates.blueCorner, [FIELD_LENGTH / 2, FIELD_WIDTH / 2]);
  closeTo(coordinates.redCorner, [-FIELD_LENGTH / 2, -FIELD_WIDTH / 2]);
  closeTo(coordinates.center, [0, 0]);
  expect(coordinates.blueLine[0]).toBeGreaterThan(0);
  closeTo(coordinates.flipped, [-2, 1]);
  closeTo(coordinates.pointer, [2, -1]);
});
