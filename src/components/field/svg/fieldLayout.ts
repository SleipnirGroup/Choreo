import { FIELD_LENGTH, FIELD_WIDTH } from "./fields/FieldDimensions";

const canvasWidth = FIELD_LENGTH + 1;
const canvasHeight = FIELD_WIDTH + 1;

export const fieldViewBox = `${-canvasWidth / 2} ${-canvasHeight / 2} ${canvasWidth} ${canvasHeight}`;
export const fieldImageTransform = `scale(1 -1) translate(${-canvasWidth / 2} ${-canvasHeight / 2})`;
export const allianceFlipTransform = "rotate(180)";
