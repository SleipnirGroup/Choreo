import { createRoot } from "react-dom/client";
import { ExpressionInput } from "@choreo/expression-ui";
import {
  dimensionsEqual,
  ExpressionLanguageClient
} from "../../../expression-lsp/ts/src/index.ts";
import { createExpressionProvider } from "../../../expression-ui-lsp/src/index.ts";
import { parseGeometryComponentId } from "../../../expression-types/src/index.ts";

const params = new URLSearchParams(window.location.search);
const client = new ExpressionLanguageClient(
  () => params.get("ws") ?? "ws://example.test/expressions"
);
const root = createRoot(document.getElementById("root"));
const provider = createExpressionProvider({
  client,
  uri: "expression://independent/editor",
  expectedType: params.get("expectedType") ?? undefined,
  expectedDimension: params.has("expectedDimension")
    ? JSON.parse(params.get("expectedDimension"))
    : undefined
});
window.serviceFixture = {
  dimensionsEqual,
  parseGeometryComponentId,
  async start() {
    await client.setVariables(
      [{ id: "width-id", name: "width", expression: "2 m" }],
      new AbortController().signal
    );
    root.render(
      <ExpressionInput
        ariaLabel="Standalone expression"
        value="initial"
        provider={provider}
        onCommit={() => true}
      />
    );
  },
  stop() {
    root.unmount();
    client.dispose();
  },
  configureDeclarations() {
    return client.setDeclarations(
      { robot: { type: "Pose" } },
      new AbortController().signal
    );
  },
  isDisconnected() {
    return client.socket === null;
  },
  analyze() {
    return client.analyze("width", new AbortController().signal);
  },
  analyzeGeometry() {
    return client.analyzeGeometryHandles(
      "rectangle",
      new AbortController().signal
    );
  }
};
