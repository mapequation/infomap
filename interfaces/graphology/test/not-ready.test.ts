import { UndirectedGraph } from "graphology";
import { expect, it } from "vitest";
import infomap from "../src/node.js";

// A test file of its own, because vitest gives each file fresh modules and the
// engine here must not have been loaded by another test.
it("asks for ready() before the synchronous functions", async () => {
  const graph = new UndirectedGraph();
  graph.mergeEdge("a", "b");
  expect(() => infomap(graph)).toThrow(/await infomap\.ready\(\)/);

  await infomap.ready();
  expect(infomap(graph)).toEqual({ a: 0, b: 0 });
});
