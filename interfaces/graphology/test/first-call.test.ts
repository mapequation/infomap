import { UndirectedGraph } from "graphology";
import { expect, it } from "vitest";
import infomap from "../src/node.js";

// A test file of its own, because vitest gives each file fresh modules: the
// first call here is the one that loads the engine.
it("loads the engine on the first synchronous call", () => {
  const graph = new UndirectedGraph();
  graph.mergeEdge("a", "b");
  expect(infomap(graph)).toEqual({ a: 0, b: 0 });
});
