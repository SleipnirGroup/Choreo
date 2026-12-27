import { useLayoutEffect, useRef, useState } from "react";
import type { GeometryComponentEdit } from "@choreo/expression-types";
import type { GeometryHandlesProps } from "./GeometryHandles";
import {
  component,
  componentValue,
  dragEdits,
  type Drag
} from "./geometryDrag";

type InteractionProps = Pick<
  GeometryHandlesProps,
  "geometry" | "frame" | "editable" | "onCommit" | "onPreview" | "onError"
>;

/**
 * Manages geometry previews, pointer capture, and keyboard commits.
 * @param props - Geometry analysis and host interaction callbacks.
 * @returns The current preview and handlers used by the overlay.
 */
export function useGeometryHandleInteraction({
  geometry,
  frame,
  editable,
  onCommit,
  onPreview,
  onError
}: InteractionProps) {
  const active = useRef<Drag | null>(null);
  const capture = useRef<SVGCircleElement | null>(null);
  const pointer = useRef<Drag["start"] | null>(null);
  const committing = useRef(false);
  const [preview, setPreview] = useState<GeometryComponentEdit[]>([]);
  const previewCallback = useRef(onPreview);
  previewCallback.current = onPreview;

  useLayoutEffect(() => {
    previewCallback.current?.(preview);
  }, [preview]);
  useLayoutEffect(() => {
    return () => {
      previewCallback.current?.([]);
    };
  }, []);

  function cancel() {
    const drag = active.current;
    active.current = null;
    pointer.current = null;
    if (drag && capture.current?.hasPointerCapture(drag.pointerId)) {
      capture.current.releasePointerCapture(drag.pointerId);
    }
    capture.current = null;
    setPreview([]);
  }

  useLayoutEffect(() => {
    cancel();
  }, [geometry]);

  useLayoutEffect(() => {
    if (!editable && !committing.current) {
      cancel();
    }
  }, [editable]);

  useLayoutEffect(() => {
    function updateSnap(event: KeyboardEvent) {
      const drag = active.current;
      const current = pointer.current;
      if (
        event.key !== "Shift" ||
        !editable ||
        !drag ||
        !current ||
        (drag.mode !== "position" &&
          drag.mode !== "polygon-position" &&
          drag.mode !== "heading" &&
          drag.mode !== "rectangle-heading" &&
          drag.mode !== "polygon-heading")
      ) {
        return;
      }
      drag.edits = dragEdits(drag, current, event.type === "keydown");
      setPreview(drag.edits);
    }
    window.addEventListener("keydown", updateSnap);
    window.addEventListener("keyup", updateSnap);
    return () => {
      window.removeEventListener("keydown", updateSnap);
      window.removeEventListener("keyup", updateSnap);
    };
  }, [editable]);

  const value = (id: string) =>
    preview.find((edit) => edit.id === id)?.value ??
    componentValue(geometry.components, id);
  const canEdit = (id: string) =>
    (editable || committing.current) &&
    Boolean(component(geometry.components, id)?.editable);
  const headingId =
    geometry.type === "Rectangle" ||
    geometry.type === "Ellipse" ||
    geometry.representation === "polygon-rectangle" ||
    geometry.representation === "rectangle-corners" ||
    geometry.representation === "regular-polygon-inscribed-circle" ||
    geometry.representation === "regular-polygon-circumscribed-circle"
      ? "center.heading"
      : "heading";
  const heading = component(geometry.components, headingId)
    ? value(headingId)
    : 0;

  function coordinates(event: React.PointerEvent<SVGElement>) {
    const svg = event.currentTarget.ownerSVGElement;
    const matrix = frame.current?.getScreenCTM();
    if (!svg || !matrix) {
      return null;
    }
    const position = svg.createSVGPoint();
    position.x = event.clientX;
    position.y = event.clientY;
    return position.matrixTransform(matrix.inverse());
  }

  function begin(
    event: React.PointerEvent<SVGCircleElement>,
    mode: Drag["mode"],
    componentPrefix: string,
    origin: Drag["center"]
  ) {
    if (
      !editable ||
      committing.current ||
      active.current ||
      event.button !== 0
    ) {
      return;
    }
    const start = coordinates(event);
    if (!start) {
      return;
    }
    event.preventDefault();
    event.stopPropagation();
    event.currentTarget.setPointerCapture(event.pointerId);
    capture.current = event.currentTarget;
    pointer.current = start;
    active.current = {
      pointerId: event.pointerId,
      geometry,
      mode,
      prefix: componentPrefix,
      start,
      center: origin,
      heading,
      edits: []
    };
  }

  function move(event: React.PointerEvent<SVGGElement>) {
    const drag = active.current;
    const current = coordinates(event);
    if (!editable || !drag || drag.pointerId !== event.pointerId || !current) {
      return;
    }
    pointer.current = current;
    const edits = dragEdits(drag, current, event.shiftKey);
    drag.edits = edits;
    setPreview(edits);
  }

  function end(event: React.PointerEvent<SVGGElement>) {
    const drag = active.current;
    if (!drag || drag.pointerId !== event.pointerId) {
      return;
    }
    const current = coordinates(event);
    if (
      editable &&
      current &&
      (drag.mode === "position" ||
        drag.mode === "polygon-position" ||
        drag.mode === "heading" ||
        drag.mode === "rectangle-heading" ||
        drag.mode === "polygon-heading")
    ) {
      drag.edits = dragEdits(drag, current, event.shiftKey);
      setPreview(drag.edits);
    }
    active.current = null;
    capture.current = null;
    pointer.current = null;
    if (!editable || drag.edits.length === 0) {
      setPreview([]);
      return;
    }
    commit(drag);
  }

  function commit(drag: Drag) {
    committing.current = true;
    void Promise.resolve()
      .then(() => onCommit(drag.geometry, drag.edits))
      .catch(onError)
      .finally(() => {
        committing.current = false;
        setPreview([]);
      });
  }

  function nudge(
    event: React.KeyboardEvent<SVGCircleElement>,
    mode: Drag["mode"],
    prefix: string,
    location: Drag["start"],
    origin: Drag["center"]
  ) {
    const directions: Record<string, Drag["start"]> = {
      ArrowLeft: { x: -1, y: 0 },
      ArrowRight: { x: 1, y: 0 },
      ArrowDown: { x: 0, y: -1 },
      ArrowUp: { x: 0, y: 1 }
    };
    const direction = directions[event.key];
    if (!direction || event.ctrlKey || event.metaKey || !editable) {
      return;
    }
    event.preventDefault();
    event.stopPropagation();
    if (active.current || committing.current) {
      return;
    }
    const factor = (event.shiftKey ? 10 : 1) * (event.altKey ? 0.1 : 1);
    const drag: Drag = {
      pointerId: -1,
      geometry,
      mode,
      prefix,
      start: location,
      center: origin,
      heading,
      edits: []
    };
    let current: Drag["start"];
    if (
      mode === "heading" ||
      mode === "rectangle-heading" ||
      mode === "polygon-heading"
    ) {
      const angle = (direction.x || direction.y) * (Math.PI / 36) * factor;
      const x = location.x - origin.x;
      const y = location.y - origin.y;
      current = {
        x: origin.x + x * Math.cos(angle) - y * Math.sin(angle),
        y: origin.y + x * Math.sin(angle) + y * Math.cos(angle)
      };
    } else if (mode === "size.x" || mode === "size.y" || mode === "radius") {
      const delta = (direction.x || direction.y) * 0.1 * factor;
      const angle = heading + (mode === "size.y" ? Math.PI / 2 : 0);
      current = {
        x: location.x + delta * Math.cos(angle),
        y: location.y + delta * Math.sin(angle)
      };
    } else {
      current = {
        x: location.x + direction.x * 0.1 * factor,
        y: location.y + direction.y * 0.1 * factor
      };
    }
    drag.edits = dragEdits(drag, current);
    if (drag.edits.length > 0) {
      setPreview(drag.edits);
      commit(drag);
    }
  }

  return {
    active,
    committing,
    value,
    canEdit,
    heading,
    begin,
    move,
    end,
    cancel,
    nudge
  };
}
