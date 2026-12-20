import Graph, { DirectedGraph, UndirectedGraph } from "graphology";
import { beforeAll, describe, expect, it } from "vitest";
import { graphToNetwork } from "../src/core.js";
import infomap from "../src/node.js";

// Two triangles joined by one edge.
function twoTriangles<G extends Graph>(graph: G) {
  for (const node of ["a", "b", "c", "x", "y", "z"]) {
    graph.addNode(node);
  }
  for (const [s, t] of [
    ["a", "b"],
    ["b", "c"],
    ["c", "a"],
    ["x", "y"],
    ["y", "z"],
    ["z", "x"],
    ["c", "x"],
  ]) {
    graph.addEdge(s, t);
  }
  return graph;
}

// A planted partition with a seeded generator, so the test graph is fixed.
function planted(groups: number, size: number, pIn: number, pOut: number) {
  let state = 42;
  const rng = () => {
    state = (state * 1103515245 + 12345) % 2147483648;
    return state / 2147483648;
  };
  const graph = new UndirectedGraph();
  const n = groups * size;
  for (let i = 0; i < n; i++) {
    graph.addNode(`n${i}`, { group: Math.floor(i / size) });
  }
  for (let i = 0; i < n; i++) {
    for (let j = i + 1; j < n; j++) {
      const same = Math.floor(i / size) === Math.floor(j / size);
      if (rng() < (same ? pIn : pOut)) {
        graph.addEdge(`n${i}`, `n${j}`);
      }
    }
  }
  return graph;
}

function sameCommunity(communities: Record<string, number>, nodes: string[]) {
  return new Set(nodes.map((node) => communities[node])).size === 1;
}

describe("infomap", () => {
  beforeAll(() => infomap.ready());

  it("finds the two triangles and labels communities from 0", () => {
    const graph = twoTriangles(new UndirectedGraph());
    const communities = infomap(graph);

    expect(Object.keys(communities).sort()).toEqual(
      ["a", "b", "c", "x", "y", "z"].sort(),
    );
    expect(sameCommunity(communities, ["a", "b", "c"])).toBe(true);
    expect(sameCommunity(communities, ["x", "y", "z"])).toBe(true);
    expect(communities.a).not.toBe(communities.x);
    expect(new Set(Object.values(communities))).toEqual(new Set([0, 1]));
  });

  it("assigns communities as a node attribute", () => {
    const graph = twoTriangles(new UndirectedGraph());
    infomap.assign(graph);
    expect(graph.getNodeAttribute("a", "community")).toBe(
      graph.getNodeAttribute("b", "community"),
    );

    infomap.assign(graph, { nodeCommunityAttribute: "module" });
    expect(graph.getNodeAttribute("x", "module")).toBe(
      graph.getNodeAttribute("x", "community"),
    );
  });

  it("returns details about the run", () => {
    const graph = twoTriangles(new UndirectedGraph());
    const details = infomap.detailed(graph);

    expect(details.count).toBe(2);
    expect(details.directed).toBe(false);
    expect(details.numLevels).toBe(2);
    expect(details.codelength).toBeGreaterThan(0);
    expect(details.relativeCodelengthSavings).toBeGreaterThan(0);
    const totalFlow = Object.values(details.flow).reduce((a, b) => a + b, 0);
    expect(totalFlow).toBeCloseTo(1, 4);
    expect(details.paths.a[0] - 1).toBe(details.communities.a);
  });

  it("recovers a planted partition", () => {
    const graph = planted(4, 30, 0.4, 0.01);
    const { communities, count } = infomap.detailed(graph);

    expect(count).toBe(4);
    for (let group = 0; group < 4; group++) {
      const members = graph.filterNodes(
        (_node, attributes) => attributes.group === group,
      );
      expect(sameCommunity(communities, members)).toBe(true);
    }
  });

  it("is deterministic for a given seed", () => {
    const graph = planted(3, 20, 0.3, 0.05);
    const first = infomap(graph, { seed: 7, numTrials: 3 });
    const second = infomap(graph, { seed: 7, numTrials: 3 });
    expect(second).toEqual(first);
  });

  it("models directed graphs as directed flow", () => {
    const graph = twoTriangles(new DirectedGraph());
    const details = infomap.detailed(graph);
    expect(details.directed).toBe(true);
    expect(Object.keys(details.communities)).toHaveLength(6);

    const undirected = infomap.detailed(graph, { directed: false });
    expect(undirected.directed).toBe(false);
    expect(sameCommunity(undirected.communities, ["a", "b", "c"])).toBe(true);
  });

  it("searches for a hierarchy with twoLevel: false", () => {
    const graph = planted(4, 30, 0.4, 0.01);
    const details = infomap.detailed(graph, { twoLevel: false });
    expect(details.numLevels).toBeGreaterThanOrEqual(2);
    for (const [node, path] of Object.entries(details.paths)) {
      expect(path.length).toBeGreaterThanOrEqual(2);
      expect(path[0] - 1).toBe(details.communities[node]);
    }
  });

  it("gives every node a community, isolated nodes included", () => {
    const graph = twoTriangles(new UndirectedGraph());
    graph.addNode("lonely");
    const communities = infomap(graph);
    expect(Object.keys(communities)).toHaveLength(7);
    expect(Number.isInteger(communities.lonely)).toBe(true);
  });

  it("returns nothing for an empty graph", () => {
    const details = infomap.detailed(new Graph());
    expect(details.communities).toEqual({});
    expect(details.count).toBe(0);
  });

  it("rejects what is not a graph", () => {
    expect(() => infomap({} as never)).toThrow(TypeError);
  });

  it("rejects non-finite edge weights", () => {
    const graph = new UndirectedGraph();
    graph.mergeEdge("a", "b", { weight: Number.POSITIVE_INFINITY });
    expect(() => infomap(graph)).toThrow(/weight/);
  });

  it("rejects non-numeric options", () => {
    const graph = twoTriangles(new UndirectedGraph());
    expect(() => infomap(graph, { markovTime: Number.NaN })).toThrow(
      /markovTime/,
    );
  });

  it("passes engine errors on", () => {
    const graph = twoTriangles(new UndirectedGraph());
    expect(() => infomap(graph, { args: ["--no-such-option"] })).toThrow(
      /Infomap exited/,
    );
  });
});

describe("infomap.async", () => {
  it("gives the same results as the synchronous functions", async () => {
    const graph = planted(4, 30, 0.4, 0.01);
    expect(await infomap.async(graph)).toEqual(infomap(graph));
    expect(await infomap.async.detailed(graph)).toEqual(
      infomap.detailed(graph),
    );

    await infomap.async.assign(graph, { nodeCommunityAttribute: "module" });
    infomap.assign(graph);
    graph.forEachNode((_node, attributes) => {
      expect(attributes.module).toBe(attributes.community);
    });
  });

  it("rejects instead of throwing", async () => {
    const graph = twoTriangles(new UndirectedGraph());
    await expect(
      infomap.async(graph, { args: ["--no-such-option"] }),
    ).rejects.toThrow(/Infomap exited/);
    await expect(infomap.async({} as never)).rejects.toThrow(TypeError);
  });

  it("runs many graphs on one engine without mixing them up", async () => {
    const graphs = [planted(3, 20, 0.4, 0.01), planted(5, 10, 0.6, 0.01)];
    const counts = await Promise.all(
      [...graphs, ...graphs].map(
        async (graph) => (await infomap.async.detailed(graph)).count,
      ),
    );
    expect(counts).toEqual([3, 5, 3, 5]);
  });
});

describe("graphToNetwork", () => {
  it("reads weights from the weight attribute by default", () => {
    const graph = new UndirectedGraph();
    graph.mergeEdge("a", "b", { weight: 3, w: 5 });
    graph.mergeEdge("b", "c", { weight: "heavy" });

    const read = (options = {}) =>
      JSON.parse(graphToNetwork(graph, options).network).edges.map(
        (edge: { weight: number }) => edge.weight,
      );
    expect(read()).toEqual([3, 1]);
    expect(read({ getEdgeWeight: "w" })).toEqual([5, 1]);
    expect(read({ getEdgeWeight: null })).toEqual([1, 1]);
    expect(
      read({
        getEdgeWeight: (_e: string, a: { weight: unknown }) =>
          a.weight === 3 ? 2 : 4,
      }),
    ).toEqual([2, 4]);
  });

  it("reads node weights only when asked to", () => {
    const graph = new DirectedGraph();
    graph.addNode("a", { teleport: 2 });
    graph.addNode("b");
    const nodes = (options = {}) =>
      JSON.parse(graphToNetwork(graph, options).network).nodes;
    expect(nodes()).toEqual([{ id: 0 }, { id: 1 }]);
    expect(nodes({ getNodeWeight: "teleport" })).toEqual([
      { id: 0, weight: 2 },
      { id: 1, weight: 1 },
    ]);
  });

  it("turns undirected edges of a mixed graph into arc pairs", () => {
    const mixed = new Graph({ type: "mixed" });
    mixed.mergeUndirectedEdge("a", "b");
    expect(graphToNetwork(mixed).directed).toBe(false);

    mixed.mergeDirectedEdge("b", "c");
    const { network, directed } = graphToNetwork(mixed);
    expect(directed).toBe(true);
    expect(JSON.parse(network).edges).toEqual([
      { source: 0, target: 1, weight: 1 },
      { source: 1, target: 0, weight: 1 },
      { source: 1, target: 2, weight: 1 },
    ]);
  });

  it("keeps a self-loop as one link", () => {
    const graph = new Graph({ type: "mixed", allowSelfLoops: true });
    graph.mergeUndirectedEdge("a", "a");
    graph.mergeDirectedEdge("a", "b");
    expect(JSON.parse(graphToNetwork(graph).network).edges).toHaveLength(2);
  });
});
