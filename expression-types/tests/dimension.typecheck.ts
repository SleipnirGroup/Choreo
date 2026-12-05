import { parseGeometryComponentId } from "../src/index";
import type { GeometryComponentEdit, ScalarDimension } from "../src/index";

const supported: ScalarDimension = {
  meter: 1,
  kilogram: 1,
  second: -2,
  ampere: 0,
  kelvin: 0,
  mole: 0,
  candela: 0,
  currency: 0,
  count: 0,
  radian: 0
};
const dimensionless: ScalarDimension = {};
const invalid: ScalarDimension = {
  // @ts-expect-error Unknown base-unit names must be rejected.
  meters: 1
};

const indexedEdit: GeometryComponentEdit = {
  id: parseGeometryComponentId("vertex.0.x"),
  value: 1
};
const invalidEdit: GeometryComponentEdit = {
  // @ts-expect-error Unvalidated indexed or unknown IDs cannot be used in edits.
  id: "vertex.-1.x",
  value: 1
};

void [supported, dimensionless, invalid, indexedEdit, invalidEdit];
