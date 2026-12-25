import { idText, nameText, weightText } from "./input-values";

export interface Node {
  id: number;
  name?: string;
  weight?: number;
}

export interface StateNode extends Omit<Node, "weight"> {
  stateId: number;
}

export interface Link {
  source: number;
  target: number;
  weight?: number;
}

export interface Network<LinkType = Link> {
  nodes?: Node[];
  links: LinkType[];
}

export interface BipartiteNetwork extends Network {
  bipartiteStartId: number;
}

export interface StateNetwork extends Required<Network> {
  states: StateNode[];
}

export type BipartiteStateNetwork = Required<BipartiteNetwork> & StateNetwork;

export interface MultilayerLink extends Link {
  sourceLayer: number;
  targetLayer: number;
}

export interface IntraLink extends Link {
  layerId: number;
}

export interface InterLink extends Omit<MultilayerLink, "source" | "target"> {
  id: number;
}

export type MultilayerNetwork = Network<MultilayerLink>;

export interface MultilayerIntraInterNetwork extends Omit<Network, "links"> {
  intra: IntraLink[];
  inter?: InterLink[];
}

export type NetworkTypes =
  | Network
  | BipartiteNetwork
  | StateNetwork
  | BipartiteStateNetwork
  | MultilayerNetwork
  | MultilayerIntraInterNetwork;

// --- infomap-network v1.0 authoring types (RFC #645) -------------------
// Construct one of these and pass `network: JSON.stringify(net)` to run().
// Infomap detects the format by content. These mirror
// test/schemas/json/infomap-network.schema.json.

export type InfomapNetworkJsonType =
  | "standard"
  | "bipartite"
  | "multilayer"
  | "state";

export interface InfomapNetworkJsonNode {
  id: number;
  name?: string;
  weight?: number;
  /** One-dimensional integer metadata (enables meta coding, like --meta-data). */
  meta?: number;
  /** Initial-partition path: [module] (≡ .clu) or [..] (≡ .tree). */
  path?: number[];
}

export interface InfomapNetworkJsonState {
  id: number;
  node: number;
  name?: string;
  weight?: number;
  path?: number[];
}

export interface InfomapNetworkJsonEdge {
  source: number;
  target: number;
  weight?: number;
  /** Multilayer only: one layer id (intra) or two (full / inter). */
  layers?: number[];
}

export interface InfomapNetworkJson {
  format: "infomap-network";
  version: "1.0";
  type?: InfomapNetworkJsonType;
  directed?: boolean;
  multilayer?: "full" | "intra" | "intra-inter";
  bipartiteStartId?: number;
  nodes?: InfomapNetworkJsonNode[];
  states?: InfomapNetworkJsonState[];
  edges: InfomapNetworkJsonEdge[];
}

const isBipartite = (network: NetworkTypes): network is BipartiteNetwork => {
  const net = network as BipartiteNetwork;
  return "bipartiteStartId" in net && !("states" in net);
};

const isState = (network: NetworkTypes): network is StateNetwork => {
  const net = network as StateNetwork;
  return "states" in net && !("bipartiteStartId" in net);
};

const isBipartiteState = (
  network: NetworkTypes,
): network is BipartiteStateNetwork => {
  const net = network as BipartiteStateNetwork;
  return "bipartiteStartId" in net && "states" in net;
};

const isMultilayer = (network: NetworkTypes): network is MultilayerNetwork => {
  const net = network as MultilayerNetwork;
  return (
    net.links != null &&
    net.links.length > 0 &&
    "sourceLayer" in net.links[0] &&
    "targetLayer" in net.links[0]
  );
};

const isMultilayerIntraInter = (
  network: NetworkTypes,
): network is MultilayerIntraInterNetwork => {
  const net = network as MultilayerIntraInterNetwork;
  return net.intra != null;
};

/**
 * Convert a legacy network object to Pajek text.
 *
 * @deprecated Prefer the `infomap-network` format: build an
 * {@link InfomapNetworkJson} and pass `network: JSON.stringify(net)` to run().
 * The format is detected by content. This object-to-Pajek path will be removed.
 */
export default function stringifyNetwork(network: NetworkTypes) {
  refuseUnwrittenParts(network);

  if (isMultilayerIntraInter(network)) {
    return multilayerIntraInterToString(network);
  } else if (isMultilayer(network)) {
    return multilayerToString(network);
  } else if (isBipartiteState(network)) {
    return bipartiteStateToString(network);
  } else if (isBipartite(network)) {
    return bipartiteToString(network);
  } else if (isState(network)) {
    return stateToString(network);
  }

  return networkToString(network as Network);
}

const isGiven = (part: unknown) =>
  part != null && !(Array.isArray(part) && part.length === 0);

/**
 * Each kind of network is written from its own parts. A part that belongs to
 * another kind would be left out and give another network, so it is refused.
 */
function refuseUnwrittenParts(network: NetworkTypes) {
  const net = network as unknown as Record<string, unknown>;
  const kind = isMultilayerIntraInter(network)
    ? "a network with intra links"
    : isMultilayer(network)
      ? "a network with multilayer links"
      : undefined;

  if (kind == null) {
    if (net.links == null) {
      throw new TypeError(
        "A network object must have links or intra. " +
          "Pass a network in the infomap-network format as JSON.stringify(network)",
      );
    }
    if (isGiven(net.inter)) {
      throw new TypeError("A network with inter links must have intra too");
    }
    return;
  }

  const others = ["states", "bipartiteStartId"];
  if (isMultilayerIntraInter(network)) others.push("links");
  for (const part of others) {
    if (isGiven(net[part])) {
      throw new TypeError(`${part} must not be given for ${kind}`);
    }
  }
}

// A missing weight is left to the engine, which reads the link with weight 1.
function weightColumn(weight: unknown, where: string) {
  return weight != null ? ` ${weightText(weight, where)}` : "";
}

function multilayerIntraInterToString(network: MultilayerIntraInterNetwork) {
  let result = nodesToString(network.nodes);

  let i = 0;
  for (const { layerId, source, target, weight } of network.intra) {
    const at = `intra[${i}]`;
    if (i++ === 0) result += "*Intra\n";
    result += `${idText(layerId, `${at}.layerId`)} `;
    result += `${idText(source, `${at}.source`)} `;
    result += idText(target, `${at}.target`);
    result += `${weightColumn(weight, `${at}.weight`)}\n`;
  }

  i = 0;
  for (const { sourceLayer, id, targetLayer, weight } of network.inter ?? []) {
    const at = `inter[${i}]`;
    if (i++ === 0) result += "*Inter\n";
    result += `${idText(sourceLayer, `${at}.sourceLayer`)} `;
    result += `${idText(id, `${at}.id`)} `;
    result += idText(targetLayer, `${at}.targetLayer`);
    result += `${weightColumn(weight, `${at}.weight`)}\n`;
  }

  return result;
}

function multilayerToString(network: MultilayerNetwork) {
  let result = `${nodesToString(network.nodes)}*Multilayer\n`;

  let i = 0;
  for (const link of network.links) {
    const { sourceLayer, source, targetLayer, target, weight } = link;
    const at = `links[${i++}]`;
    result += `${idText(sourceLayer, `${at}.sourceLayer`)} `;
    result += `${idText(source, `${at}.source`)} `;
    result += `${idText(targetLayer, `${at}.targetLayer`)} `;
    result += idText(target, `${at}.target`);
    result += `${weightColumn(weight, `${at}.weight`)}\n`;
  }

  return result;
}

function bipartiteHeader(network: BipartiteNetwork) {
  return `*Bipartite ${idText(network.bipartiteStartId, "bipartiteStartId")}\n`;
}

function bipartiteStateToString(network: BipartiteStateNetwork) {
  return (
    nodesToString(network.nodes) +
    statesToString(network.states) +
    linksToString(network.links, bipartiteHeader(network))
  );
}

function bipartiteToString(network: BipartiteNetwork) {
  return (
    nodesToString(network.nodes) +
    linksToString(network.links, bipartiteHeader(network))
  );
}

function stateToString(network: StateNetwork) {
  return (
    nodesToString(network.nodes) +
    statesToString(network.states) +
    linksToString(network.links)
  );
}

function networkToString(network: Network) {
  return nodesToString(network.nodes) + linksToString(network.links);
}

function nodesToString(nodes: Node[] | null | undefined) {
  let result = "";

  let i = 0;
  for (const { id, name, weight } of nodes ?? []) {
    const at = `nodes[${i}]`;
    if (i++ === 0) result += "*Vertices\n";
    const node = idText(id, `${at}.id`);
    result += `${node} ${nameText(name ?? node, `${at}.name`)}`;
    result += `${weightColumn(weight, `${at}.weight`)}\n`;
  }

  return result;
}

function statesToString(nodes: StateNode[]) {
  let result = "";

  let i = 0;
  for (const { stateId, id, name } of nodes) {
    const at = `states[${i}]`;
    if (i++ === 0) result += "*States\n";
    result += `${idText(stateId, `${at}.stateId`)} ${idText(id, `${at}.id`)}`;
    if (name != null) result += ` ${nameText(name, `${at}.name`)}`;
    result += "\n";
  }

  return result;
}

function linksToString(links: Link[], header = "*Links\n") {
  let result = "";

  let i = 0;
  for (const link of links) {
    const { source, target, weight } = link;
    const at = `links[${i}]`;
    // The first link decides whether the network is multilayer.
    const { sourceLayer, targetLayer } = link as Partial<MultilayerLink>;
    if (sourceLayer != null || targetLayer != null) {
      throw new TypeError(
        `${at}: give sourceLayer and targetLayer on every link or on none, in an array of links`,
      );
    }
    if (i++ === 0) result += header;
    result += `${idText(source, `${at}.source`)} `;
    result += idText(target, `${at}.target`);
    result += `${weightColumn(weight, `${at}.weight`)}\n`;
  }

  return result;
}
