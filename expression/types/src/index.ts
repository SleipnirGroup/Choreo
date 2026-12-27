/** Base-unit names used by expression and project dimension exponents. */
export const dimensionBaseUnits = [
  "meter",
  "kilogram",
  "second",
  "ampere",
  "kelvin",
  "mole",
  "candela",
  "currency",
  "count",
  "radian"
] as const;

/** A supported base-unit name. */
export type DimensionBaseUnit = (typeof dimensionBaseUnits)[number];

/** Sparse base-unit exponents; omitted units have exponent zero. */
export type ScalarDimension = Partial<Record<DimensionBaseUnit, number>>;

/**
 * Checks whether a string is a supported base-unit name.
 * @param value - Base-unit name to check.
 * @returns True if the name is supported.
 */
export function isDimensionBaseUnit(value: string): value is DimensionBaseUnit {
  return dimensionBaseUnits.some((unit) => unit === value);
}

/**
 * Converts a UTF-8 byte boundary to a UTF-16 position in the same source.
 * Returns undefined for out-of-range offsets and offsets inside a character.
 */
export function utf8ByteOffsetToUtf16(
  source: string,
  byteOffset: number
): number | undefined {
  if (!Number.isInteger(byteOffset) || byteOffset < 0) return undefined;
  const encoder = new TextEncoder();
  let bytes = 0;
  let position = 0;
  for (const character of source) {
    if (bytes >= byteOffset) break;
    bytes += encoder.encode(character).length;
    position += character.length;
  }
  return bytes === byteOffset ? position : undefined;
}

/**
 * Compares dimension exponents, treating omitted units as zero.
 * @param left - First sparse dimension.
 * @param right - Second sparse dimension.
 * @returns True if the dimensions have equal exponents.
 * @throws If either dimension contains an unknown base-unit name.
 */
export function dimensionsEqual(
  left: ScalarDimension,
  right: ScalarDimension
): boolean {
  const keys = new Set([...Object.keys(left), ...Object.keys(right)]);
  let equal = true;
  for (const key of keys) {
    if (!isDimensionBaseUnit(key)) {
      throw new Error(`Unknown dimension base unit: ${key}`);
    }
    if ((left[key] ?? 0) !== (right[key] ?? 0)) {
      equal = false;
    }
  }
  return equal;
}

export interface CompletionRequest {
  expression: string;
  // Positions and edit offsets are UTF-16 code units.
  cursor: number;
  manual: boolean;
}

export interface CompletionItem {
  label: string;
  kind: string;
  detail: string;
  signatures: string[];
  edit: {
    start: number;
    end: number;
    text: string;
    cursor: number;
    /** Snippet tab stops, with offsets relative to `text` in UTF-16 code units. */
    tabstops?: { index: number; start: number; end: number }[];
  };
}

export interface CompletionResult {
  items: CompletionItem[];
  signatures: {
    label: string;
    parameters: { label: [number, number] }[];
  }[];
  activeParameter?: number;
  argumentDiagnostic?: string;
  /** UTF-16 range of the incompatible argument, when known. */
  argumentDiagnosticRange?: { from: number; to: number };
  syntaxDiagnostic?: string;
  /** UTF-16 position of the syntax diagnostic, when available. */
  syntaxDiagnosticOffset?: number;
  /** Exclusive UTF-16 end of the syntax diagnostic, when available. */
  syntaxDiagnosticEndOffset?: number;
  /** Specific syntax error category, when known. */
  syntaxDiagnosticKind?: "unterminated-string";
}

/** Result of evaluating an expression in an expression context. */
export interface ExpressionAnalysis {
  /** Evaluation status of the source expression. */
  status: "valid" | "incomplete" | "invalid";
  /** IDs of variables referenced by the expression. */
  dependencies: string[];
  /** Evaluated value and its type, when available. */
  preview?: {
    type: string;
    value: unknown;
    dimension?: ScalarDimension;
  };
  /** Evaluation or parsing error, optionally with a UTF-8 byte offset. */
  diagnostic?: {
    kind: "incomplete" | "syntax" | "evaluation";
    message: string;
    offset?: number;
    /** Exclusive UTF-8 byte offset, when the error has a source range. */
    endOffset?: number;
  };
}

declare const indexedGeometryComponentId: unique symbol;

/** A validated corner or vertex component ID with a nonnegative integer index. */
export type IndexedGeometryComponentId = string & {
  readonly [indexedGeometryComponentId]: true;
};

/** An analyzed geometry component identifier. */
export type GeometryComponentId =
  | "x"
  | "y"
  | "heading"
  | "center.x"
  | "center.y"
  | "center.heading"
  | "size.x"
  | "size.y"
  | "radius"
  | "vertexCount"
  | IndexedGeometryComponentId;

/**
 * Validates a geometry component identifier, including indexed components.
 * @param id - Identifier received from a caller or service.
 * @returns True if the identifier is valid.
 */
export function isGeometryComponentId(id: string): id is GeometryComponentId {
  return (
    [
      "x",
      "y",
      "heading",
      "center.x",
      "center.y",
      "center.heading",
      "size.x",
      "size.y",
      "radius",
      "vertexCount"
    ].includes(id) ||
    /^(corner|vertex)\.(0|[1-9]\d*)\.(x|y)$/.test(id) ||
    /^corner\.(0|[1-9]\d*)\.heading$/.test(id)
  );
}

/**
 * Converts a valid geometry component identifier to its validated type.
 * @param id - Identifier to validate.
 * @returns The validated component identifier.
 * @throws If the identifier is not a supported component.
 */
export function parseGeometryComponentId(id: string): GeometryComponentId {
  if (!isGeometryComponentId(id)) {
    throw new Error(`Invalid geometry component identifier: ${id}`);
  }
  return id;
}

/** An evaluated component and whether its source can be rewritten. */
export interface GeometryComponent {
  /** Stable identifier within the analyzed geometry. */
  id: GeometryComponentId;
  /** Evaluated value in meters, or radians for a heading. */
  value: number;
  /** Whether this component can be rewritten in the analyzed source. */
  editable: boolean;
  /** Explanation when the component cannot be rewritten; empty when editable. */
  reason: string;
}

/** A requested component value in meters, or radians for heading. */
export interface GeometryComponentEdit {
  /** Identifier of the analyzed component to rewrite. */
  id: GeometryComponentId;
  /** Requested value in meters, or radians for a heading. */
  value: number;
  /** Write a heading as degrees rounded to 0.001 degree instead of radians. */
  format?: "degrees";
}

/** Geometry types understood by the expression service. */
export const geometryTypes = [
  "Pose",
  "Translation",
  "Polygon",
  "Rotation",
  "Transform",
  "Rectangle",
  "Ellipse"
] as const;
/** The evaluated geometry type. */
export type GeometryType = (typeof geometryTypes)[number];

/** Constructor representations used to select geometry controls. */
export const geometryRepresentations = [
  "standard",
  "polygon-rectangle",
  "rectangle-corners",
  "circle",
  "regular-polygon-inscribed-circle",
  "regular-polygon-circumscribed-circle"
] as const;
/** The source constructor representation of evaluated geometry. */
export type GeometryRepresentation = (typeof geometryRepresentations)[number];

/**
 * Checks whether a value names a supported geometry type.
 * @param value - Type name to check.
 * @returns True if the type is supported.
 */
export function isGeometryType(value: string): value is GeometryType {
  return geometryTypes.some((type) => type === value);
}

/**
 * Checks whether a value names a supported geometry representation.
 * @param value - Representation name to check.
 * @returns True if the representation is supported.
 */
export function isGeometryRepresentation(
  value: string
): value is GeometryRepresentation {
  return geometryRepresentations.some(
    (representation) => representation === value
  );
}

/**
 * Connection- and evaluation-context-bound analysis of a geometry expression.
 * Discard handles on reconnect or context change and verify source freshness
 * before applying a rewrite. The service may also evict older handles.
 */
export interface GeometryHandles {
  /** Opaque handle identifying the analyzed source in the current connection. */
  handleId: string;
  /** Evaluated geometry type. */
  type: GeometryType;
  /** Source constructor representation, independent of editability. */
  representation: GeometryRepresentation;
  /**
   * Values in meters or radians. Rectangle size.x/y are full widths; ellipse
   * size.x/y are semi-axis lengths. Polygon vertices are ordered x, y pairs.
   */
  components: GeometryComponent[];
  /** Whether the inline polygon supports insertion and, when large enough, removal. */
  canInsertVertex: boolean;
}
