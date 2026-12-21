# graphology-communities-infomap

[Infomap](https://www.mapequation.org/infomap/) community detection for
[graphology](https://graphology.github.io), with the same shape as
[`graphology-communities-louvain`](https://www.npmjs.com/package/graphology-communities-louvain).

Infomap finds the communities that best compress a description of a random
walk on the network, as measured by the
[map equation](https://www.mapequation.org/publications.html#Rosvall-Axelsson-Bergstrom-2009-Map-equation).
It handles weighted, directed and undirected networks, and does not have the
resolution limit of modularity, so it also finds many small communities in a
large network.

The package runs the C++ engine compiled to WebAssembly. In Node.js it runs
in the calling thread, on a build that ships with this package and loads
synchronously. In browsers it runs in a web worker, from
[`@mapequation/infomap`](https://www.npmjs.com/package/@mapequation/infomap).

## References

> M. Rosvall and C. T. Bergstrom, « Maps of random walks on complex networks
> reveal community structure », Proc. Natl. Acad. Sci. USA 105, 1118 (2008).
> https://doi.org/10.1073/pnas.0706851105

> M. Rosvall and C. T. Bergstrom, « Multilevel compression of random walks on
> networks reveals hierarchical organization in large integrated systems »,
> PLoS ONE 6, e18209 (2011). https://doi.org/10.1371/journal.pone.0018209

## Installation

```
npm install graphology-communities-infomap
```

## Usage

In Node.js, the functions are synchronous and work like their Louvain
counterparts. The WebAssembly engine loads on the first call, which takes some
tens of milliseconds, and is reused after that.

```js
import infomap from "graphology-communities-infomap";

// To retrieve the partition
const communities = infomap(graph);

// To directly assign communities as a node attribute
infomap.assign(graph);

// If you need to pass custom options
infomap.assign(graph, {
  numTrials: 10,
  markovTime: 1.2,
});

// If you want to return some details about the algorithm's execution
const details = infomap.detailed(graph);

// If you want to ignore your graph's weights
infomap.assign(graph, { getEdgeWeight: null });
```

`infomap.async`, `infomap.async.assign` and `infomap.async.detailed` take the
same arguments and return promises. In browsers, only these work: Infomap runs
in a web worker there, so the page stays responsive, and a worker answers
asynchronously.

```js
const communities = await infomap.async(graph);
await infomap.async.assign(graph);
```

With CommonJS, use `require("graphology-communities-infomap").default`.

Community labels are integers from 0 to `count - 1`, ordered by the flow in
each community: community 0 carries the most flow.

Directed graphs give directed flow. A mixed graph gives directed flow when it
has at least one directed edge, and its undirected edges then count as a pair
of opposite arcs. Parallel edges of a multi graph add up. Use `directed` to
override.

A node with no flow, such as an isolated node, can end up in any community,
because where it goes does not change the codelength.

_Arguments_

- **graph** _Graph_: target graph.
- **options** _?object_: options:
  - **getEdgeWeight** _?string\|function_ [`weight`]: name of the edges'
    weight attribute or getter function. `null` ignores weights.
  - **getNodeWeight** _?string\|function_ [`null`]: name of a node attribute,
    or getter, with teleportation weights for directed flow.
  - **nodeCommunityAttribute** _?string_ [`community`]: name of the community
    attribute.
  - **directed** _?boolean_: model the flow as directed. Defaults to the
    graph's type, as described above.
  - **twoLevel** _?boolean_ [`true`]: search for a two-level partition. With
    `false`, Infomap searches for a hierarchy of nested communities:
    `communities` holds the top level and `detailed().paths` the full path of
    each node in the tree.
  - **numTrials** _?number_ [`1`]: number of independent searches; the best is
    kept.
  - **seed** _?number_ [`123`]: seed of the random number generator. Runs are
    reproducible for a given seed.
  - **markovTime** _?number_ [`1`]: scales the codelength of moving between
    communities. Values above 1 give fewer and larger communities.
  - **regularized** _?boolean_ [`false`]: add a Bayesian prior on the
    network, which helps on sparse or incomplete data.
  - **args** _?string\|string[]_: further
    [Infomap options](https://www.mapequation.org/infomap/#Parameters), such as
    `["--core-loop-limit", "10"]`.

_Detailed Output_

- **communities** [`object`]: partition of the graph.
- **count** [`number`]: number of communities in the partition.
- **codelength** [`number`]: codelength of the partition, in bits.
- **relativeCodelengthSavings** [`number`]: share of the one-module
  codelength that the partition saves.
- **numLevels** [`number`]: number of levels of the module tree, the leaf
  level included.
- **paths** [`object`]: path of each node in the module tree, 1-based as in
  Infomap's own output.
- **flow** [`object`]: stationary flow of each node.
- **directed** [`boolean`]: whether the flow was modelled as directed.

## Development

The package lives in `interfaces/graphology` of the
[Infomap repository](https://github.com/mapequation/infomap). Build its
engine with Emscripten from the repository root before testing:

```
make build-graphology
cd interfaces/graphology
npm ci
npm test
```

## License

Infomap is released under a dual licence. The code is available under the GNU
General Public License version 3 or any later version; see
`LICENSE_GPLv3.txt`. For a non-copyleft license, please contact us through
[mapequation.org](https://www.mapequation.org/about.html).
