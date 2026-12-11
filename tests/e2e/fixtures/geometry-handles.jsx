import { useRef, useState } from "react";
import { createRoot } from "react-dom/client";
import GeometryHandles from "../../../expression/ui/src/GeometryHandles";

const entry = (id, value, editable = true) => ({
  id,
  value,
  editable,
  reason: editable ? "" : "locked"
});

const geometries = {
  position: {
    handleId: "position",
    type: "Translation",
    representation: "standard",
    components: [entry("x", 1), entry("y", 2, false)],
    canInsertVertex: false
  },
  rotation: {
    handleId: "rotation",
    type: "Rotation",
    representation: "standard",
    components: [entry("heading", 0)],
    canInsertVertex: false
  },
  rectangle: {
    handleId: "rectangle",
    type: "Rectangle",
    representation: "standard",
    components: [
      entry("center.x", 1),
      entry("center.y", 2),
      entry("center.heading", Math.PI / 2),
      entry("size.x", 2),
      entry("size.y", 1)
    ],
    canInsertVertex: false
  },
  circle: {
    handleId: "circle",
    type: "Ellipse",
    representation: "circle",
    components: [
      entry("center.x", 1),
      entry("center.y", 2),
      entry("center.heading", 0),
      entry("radius", 0.05)
    ],
    canInsertVertex: false
  },
  regularInscribed: {
    handleId: "regular-inscribed",
    type: "Polygon",
    representation: "regular-polygon-inscribed-circle",
    components: [
      entry("center.x", 2),
      entry("center.y", 2),
      entry("center.heading", Math.PI / 2),
      entry("radius", 1),
      entry("vertexCount", 4)
    ],
    canInsertVertex: false
  },
  regularCircumscribed: {
    handleId: "regular-circumscribed",
    type: "Polygon",
    representation: "regular-polygon-circumscribed-circle",
    components: [
      entry("center.x", 2),
      entry("center.y", 2),
      entry("center.heading", Math.PI / 2),
      entry("radius", 1),
      entry("vertexCount", 4)
    ],
    canInsertVertex: false
  },
  polygon: {
    handleId: "polygon",
    type: "Polygon",
    representation: "standard",
    components: [
      entry("vertex.0.x", 1),
      entry("vertex.0.y", 1),
      entry("vertex.1.x", 3),
      entry("vertex.1.y", 1),
      entry("vertex.2.x", 2),
      entry("vertex.2.y", 3)
    ],
    canInsertVertex: false
  }
};

function Fixture() {
  const [editable, setEditable] = useState(true);
  const [geometry, setGeometry] = useState(geometries.position);
  const frame = useRef(null);
  const state = useRef({
    commits: [],
    errors: [],
    behavior: "resolve"
  }).current;
  state.setEditable = setEditable;
  state.setGeometry = (name) => setGeometry(geometries[name]);
  window.geometryTest = state;
  return (
    <svg viewBox="0 0 5 5" width="500" height="500">
      <g ref={frame}>
        <GeometryHandles
          geometry={geometry}
          frame={frame}
          editable={editable}
          onCommit={(snapshot, edits) => {
            state.commits.push({ handleId: snapshot.handleId, edits });
            if (state.behavior === "reject") {
              return Promise.reject(new Error("commit failed"));
            }
            if (state.behavior === "hold") {
              return new Promise((resolve) => {
                state.release = resolve;
              });
            }
            return Promise.resolve();
          }}
          onError={(error) => state.errors.push(error.message)}
        />
      </g>
    </svg>
  );
}

createRoot(document.getElementById("root")).render(<Fixture />);
