import { after } from "node:test";
import { createServer } from "vite";

globalThis.DOMMatrix ??= class DOMMatrix {
  static fromFloat32Array() {
    return new DOMMatrix();
  }
};

const server = await createServer({
  logLevel: "error",
  server: { middlewareMode: true, ws: false, watch: { ignored: ["**"] } },
  appType: "custom"
});
after(() => server.close());

const { doc } = await server.ssrLoadModule("/src/document/DocumentManager.ts");

export function createDocument(contents) {
  doc.replace(contents);
  return doc;
}
