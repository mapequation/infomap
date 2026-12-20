import type { Tree } from "@mapequation/infomap/node";
import type {
  AbstractGraph as Graph,
  Attributes,
  EdgeMapper,
  NodeMapper,
} from "graphology-types";

/** Community labels keyed by node, from 0 to `count - 1`. */
export type InfomapMapping = { [node: string]: number };

export type InfomapOptions<
  NodeAttributes extends Attributes = Attributes,
  EdgeAttributes extends Attributes = Attributes,
> = {
  /**
   * Name of the edge weight attribute, or a getter. `null` ignores weights.
   * A missing or non-numeric weight counts as 1. Default `"weight"`.
   */
  getEdgeWeight?:
    | keyof EdgeAttributes
    | EdgeMapper<number, NodeAttributes, EdgeAttributes>
    | null;
  /**
   * Name of a node weight attribute, or a getter, for teleportation weights in
   * directed networks. Default `null`: every node weighs the same.
   */
  getNodeWeight?:
    | keyof NodeAttributes
    | NodeMapper<number, NodeAttributes>
    | null;
  /** Node attribute `assign` writes the community to. Default `"community"`. */
  nodeCommunityAttribute?: string;
  /**
   * Model the flow as directed. Default: directed for a directed graph, and for
   * a mixed graph with at least one directed edge, where each undirected edge
   * becomes a pair of opposite arcs.
   */
  directed?: boolean;
  /**
   * Search for a two-level partition. Default `true`. With `false`, Infomap
   * searches for a hierarchy: `communities` holds the top level and
   * `detailed().paths` the full tree path of each node.
   */
  twoLevel?: boolean;
  /** Number of independent searches; the best one is kept. Default 1. */
  numTrials?: number;
  /** Seed of the random number generator. Default 123. */
  seed?: number;
  /** Markov time; above 1 gives fewer and larger communities. Default 1. */
  markovTime?: number;
  /** Add a Bayesian prior that helps on sparse or incomplete networks. */
  regularized?: boolean;
  /**
   * Further Infomap command line options, such as `["--core-loop-limit", "10"]`.
   * Output options are set by this package.
   */
  args?: string | string[];
};

export type DetailedInfomapOutput = {
  /** Top-level community of each node, from 0 (the module with most flow). */
  communities: InfomapMapping;
  /** Number of top-level communities. */
  count: number;
  /** Codelength of the partition, in bits. */
  codelength: number;
  /** Codelength saved compared with putting all nodes in one module. */
  relativeCodelengthSavings: number;
  /** Number of levels in the tree, the leaf level included. */
  numLevels: number;
  /** Path of each node in the module tree, 1-based as in Infomap's output. */
  paths: { [node: string]: number[] };
  /** Stationary flow of each node. */
  flow: { [node: string]: number };
  /** Whether the flow was modelled as directed. */
  directed: boolean;
};

/**
 * How a runtime runs Infomap on an infomap-network JSON document, returning
 * its json output.
 */
export interface InfomapBackend {
  /** Loads the engine, so `runSync` can be called. */
  ready(): Promise<void>;
  /** Runs synchronously; throws if the engine is not loaded or cannot be. */
  runSync(network: string, args: string[]): Tree;
  runAsync(network: string, args: string[]): Promise<Tree>;
}

type Generic<Return> = <
  NodeAttributes extends Attributes = Attributes,
  EdgeAttributes extends Attributes = Attributes,
>(
  graph: Graph<NodeAttributes, EdgeAttributes>,
  options?: InfomapOptions<NodeAttributes, EdgeAttributes>,
) => Return;

export interface IInfomapAsync extends Generic<Promise<InfomapMapping>> {
  assign: Generic<Promise<void>>;
  detailed: Generic<Promise<DetailedInfomapOutput>>;
}

export interface IInfomap extends Generic<InfomapMapping> {
  assign: Generic<void>;
  detailed: Generic<DetailedInfomapOutput>;
  /**
   * Loads the WebAssembly engine. Await it once before the synchronous
   * functions, which are available in Node.js.
   */
  ready(): Promise<void>;
  /** The same functions returning promises; they load the engine themselves. */
  async: IInfomapAsync;
}

type AnyGraph = Graph<Attributes, Attributes>;
type AnyOptions = InfomapOptions<Attributes, Attributes>;

function coerceWeight(value: unknown) {
  return typeof value === "number" && !Number.isNaN(value) ? value : 1;
}

function edgeWeightGetter(
  target: AnyOptions["getEdgeWeight"],
): EdgeMapper<number> {
  if (target === null) {
    return () => 1;
  }
  if (typeof target === "function") {
    return (edge, attributes, source, target_, sa, ta, undirected) =>
      coerceWeight(
        target(edge, attributes, source, target_, sa, ta, undirected),
      );
  }
  const name = target ?? "weight";
  return (_edge, attributes) => coerceWeight(attributes[name]);
}

function nodeWeightGetter(
  target: AnyOptions["getNodeWeight"],
): NodeMapper<number> | null {
  if (target === null || target === undefined) {
    return null;
  }
  if (typeof target === "function") {
    return (node, attributes) => coerceWeight(target(node, attributes));
  }
  return (_node, attributes) => coerceWeight(attributes[target]);
}

function isGraph(value: unknown): value is AnyGraph {
  return (
    value !== null &&
    typeof value === "object" &&
    typeof (value as AnyGraph).forEachEdge === "function" &&
    typeof (value as AnyGraph).forEachNode === "function"
  );
}

function numberArg(name: string, value: number | undefined, flag: string) {
  if (value === undefined) {
    return [];
  }
  if (typeof value !== "number" || !Number.isFinite(value)) {
    throw new TypeError(
      `graphology-communities-infomap: ${name} must be a finite number`,
    );
  }
  return [flag, String(value)];
}

function buildArgs(options: AnyOptions) {
  const extra = options.args ?? [];
  const args = [
    ...(typeof extra === "string" ? extra.split(/\s+/).filter(Boolean) : extra),
    ...numberArg("numTrials", options.numTrials, "--num-trials"),
    ...numberArg("seed", options.seed, "--seed"),
    ...numberArg("markovTime", options.markovTime, "--markov-time"),
  ];
  if (options.twoLevel ?? true) {
    args.push("--two-level");
  }
  if (options.regularized) {
    args.push("--regularized");
  }
  // Last, so they win over the same options in `args`.
  args.push("--output", "json", "--silent");
  return args;
}

function inferDirected(graph: AnyGraph) {
  if (graph.type === "directed") {
    return true;
  }
  return graph.type === "mixed" && graph.directedSize > 0;
}

/** Builds the infomap-network document and the node keys indexed by id. */
export function graphToNetwork(graph: AnyGraph, options: AnyOptions = {}) {
  const directed = options.directed ?? inferDirected(graph);
  const getEdgeWeight = edgeWeightGetter(options.getEdgeWeight);
  const getNodeWeight = nodeWeightGetter(options.getNodeWeight);

  const keys: string[] = [];
  const ids = new Map<string, number>();
  const nodes: { id: number; weight?: number }[] = [];
  graph.forEachNode((node, attributes) => {
    const id = keys.length;
    keys.push(node);
    ids.set(node, id);
    nodes.push(
      getNodeWeight ? { id, weight: getNodeWeight(node, attributes) } : { id },
    );
  });

  const edges: { source: number; target: number; weight: number }[] = [];
  graph.forEachEdge((edge, attributes, source, target, sa, ta, undirected) => {
    const weight = getEdgeWeight(
      edge,
      attributes,
      source,
      target,
      sa,
      ta,
      undirected,
    );
    if (!Number.isFinite(weight)) {
      throw new TypeError(
        `graphology-communities-infomap: edge "${edge}" has weight ${weight}`,
      );
    }
    const s = ids.get(source) as number;
    const t = ids.get(target) as number;
    edges.push({ source: s, target: t, weight });
    if (directed && undirected && s !== t) {
      edges.push({ source: t, target: s, weight });
    }
  });

  const network = {
    format: "infomap-network",
    version: "1.0",
    directed,
    nodes,
    edges,
  };
  return { network: JSON.stringify(network), keys, directed };
}

function checkGraph(graph: unknown): asserts graph is AnyGraph {
  if (!isGraph(graph)) {
    throw new TypeError(
      "graphology-communities-infomap: the given graph is not a valid graphology instance",
    );
  }
}

function toDetailed(
  keys: string[],
  directed: boolean,
  tree: Tree | null,
): DetailedInfomapOutput {
  const communities: InfomapMapping = {};
  const paths: { [node: string]: number[] } = {};
  const flow: { [node: string]: number } = {};

  if (!tree) {
    return {
      communities,
      count: 0,
      codelength: 0,
      relativeCodelengthSavings: 0,
      numLevels: 0,
      paths,
      flow,
      directed,
    };
  }

  for (const node of tree.nodes) {
    const key = keys[node.id];
    communities[key] = node.path[0] - 1;
    paths[key] = node.path;
    flow[key] = node.flow ?? 0;
  }

  return {
    communities,
    count: tree.numTopModules,
    codelength: tree.codelength,
    relativeCodelengthSavings: tree.relativeCodelengthSavings,
    numLevels: tree.numLevels,
    paths,
    flow,
    directed,
  };
}

function assignCommunities(
  graph: AnyGraph,
  communities: InfomapMapping,
  options: AnyOptions,
) {
  const attribute = options.nodeCommunityAttribute ?? "community";
  graph.updateEachNodeAttributes((node, attributes) => {
    attributes[attribute] = communities[node];
    return attributes;
  });
}

export function createInfomap(backend: InfomapBackend): IInfomap {
  function detailed(
    graph: AnyGraph,
    options: AnyOptions = {},
  ): DetailedInfomapOutput {
    checkGraph(graph);
    const { network, keys, directed } = graphToNetwork(graph, options);
    const tree =
      keys.length === 0 ? null : backend.runSync(network, buildArgs(options));
    return toDetailed(keys, directed, tree);
  }

  async function detailedAsync(
    graph: AnyGraph,
    options: AnyOptions = {},
  ): Promise<DetailedInfomapOutput> {
    checkGraph(graph);
    const { network, keys, directed } = graphToNetwork(graph, options);
    const tree =
      keys.length === 0
        ? null
        : await backend.runAsync(network, buildArgs(options));
    return toDetailed(keys, directed, tree);
  }

  const infomapAsync = (async (graph: AnyGraph, options?: AnyOptions) =>
    (await detailedAsync(graph, options)).communities) as IInfomapAsync;
  infomapAsync.detailed = detailedAsync as IInfomapAsync["detailed"];
  infomapAsync.assign = (async (graph: AnyGraph, options: AnyOptions = {}) => {
    assignCommunities(
      graph,
      (await detailedAsync(graph, options)).communities,
      options,
    );
  }) as IInfomapAsync["assign"];

  const infomap = ((graph: AnyGraph, options?: AnyOptions) =>
    detailed(graph, options).communities) as IInfomap;
  infomap.detailed = detailed as IInfomap["detailed"];
  infomap.assign = ((graph: AnyGraph, options: AnyOptions = {}) => {
    assignCommunities(graph, detailed(graph, options).communities, options);
  }) as IInfomap["assign"];
  infomap.ready = () => backend.ready();
  infomap.async = infomapAsync;

  return infomap;
}
