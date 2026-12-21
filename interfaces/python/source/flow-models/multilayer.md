---
jupytext:
  text_representation:
    format_name: myst
kernelspec:
  display_name: Python 3
  language: python
  name: python3
---

# Multilayer networks

{bdg-warning-line}`Flow model`

```{admonition} At a glance
:class: tip
A multilayer network lets the same physical node live in several layers at once.
Infomap can then discover that a person belongs to one community at work and a
different one at home, without collapsing those contexts into one network.
```

## Why aggregating layers loses structure

Many real systems involve the same actors interacting through several kinds of
relationship at once. Scientists collaborate on papers and correspond by email;
passengers fly between airports on different airlines. Collapse the interaction
types into one network and you lose the contextual information that defines who
belongs to which community in each setting.

A **multilayer network** preserves those contexts because it keeps each
interaction type in its own layer. The same physical entity exists in each
layer where it participates, but its neighbourhood and community membership
can differ from layer to layer. Aggregating the layers into one network can
distort both the topology and the community structure
{cite:p}`domenico2015multilayer`.

Multilayer networks also express **overlapping communities**: because the same
physical entity lives in several layers, Infomap can place it in a different
module in each. The next sections show the mechanism.

## One node, several layers

Think of a research collaboration network. Layer 1 records co-authorship on
machine-learning papers; Layer 2 records co-authorship on statistics papers.
Researcher Alice publishes in both fields. Her Layer-1 state node connects to her
ML co-authors, her Layer-2 state node to her statistics co-authors. Those are two
different neighbourhoods.

Infomap runs a random walk across all the state nodes. The walk stays in its
current layer most of the time and crosses to another at rate $r$, the **relax
rate**. When it rarely crosses ($r$ small), each layer behaves on its own and
Alice lands in a different module in each of her layers. When it crosses freely
($r = 1$), the layers fuse and Alice gets one module. The default $r = 0.15$
relaxes the layer constraint about once in seven steps (the relaxed step can
land back in the current layer, so actual switches are rarer). This is enough
coupling to respect the multiplex structure, but not enough to wash out the
per-layer signal.

The key step is that here a state node is a physical node's presence in one
layer; the rest of the physical-node/state-node mechanism is generic
({doc}`/concepts/state-nodes-and-higher-order-flow`). A physical node that lands
in two modules is thus bi-modular, with a flow signature that differs by layer
{cite:p}`edler2017higher`.

## State nodes and the relax rate

A multilayer network has $L$ layers over a shared set of physical nodes. Each
physical node $i$ in layer $\alpha$ becomes a **state node** $(i, \alpha)$.
Links within a layer (intra-layer) connect state nodes in the same layer;
links across layers (inter-layer) connect state nodes in different layers.

Without empirical inter-layer link weights, Infomap models inter-layer movement
with a relax rate $r \in [0, 1]$. At each step, the random walker follows
intra-layer links with probability $1 - r$. With probability $r$ it relaxes the
layer constraint, freely following any link of the physical node across all
layers:

$$
\mathcal{P}_{ij}^{\alpha\beta}(r) =
  (1 - r)\,\delta_{\alpha\beta}\,\frac{w_{ij}^{\beta}}{s_i^{\beta}}
  + r\,\frac{w_{ij}^{\beta}}{S_i}
$$

where $s_i^{\beta}$ is the intra-layer out-strength of node $i$ in layer
$\beta$, and $S_i = \sum_\beta s_i^\beta$ is the total out-strength across all
layers. Setting $r = 0$ decouples layers completely; $r = 1$ is equivalent to
running Infomap on the aggregated single-layer network (but still allowing
overlap).

The relax-rate walk above runs over these state nodes. When $(i, \alpha)$ and
$(i, \beta)$ split across modules, physical node $i$ is bi-modular — the generic
overlap mechanism of {doc}`/concepts/state-nodes-and-higher-order-flow`.

:::{toggle}
**State node transition probabilities (full derivation)**

A multilayer network is a set of state nodes $\{(i, \alpha)\}$ with two kinds
of link weight. Intra-layer link weights $w_{ij}^\alpha$ connect $i$ and $j$
within layer $\alpha$. Inter-layer link weights $D_i^{\alpha\beta}$ connect
physical node $i$ from layer $\alpha$ to layer $\beta$. The general transition
probability is

$$
\mathcal{P}_{ij}^{\alpha\beta}
= \frac{D_i^{\alpha\beta}}{S_i^{\alpha}}\,\frac{w_{ij}^{\beta}}{s_i^{\beta}},
$$

where $S_i^\alpha = \sum_\beta D_i^{\alpha\beta}$ is the inter-layer
out-strength of node $i$ from layer $\alpha$.

When no empirical inter-layer data are available, setting
$D_i^{\alpha\beta} = (1-r)\delta_{\alpha\beta}S_i + r\,s_i^\beta$ recovers the
relax-rate formula above {cite:p}`domenico2015multilayer`, with the default
$r = 0.15$ interpreted as in the narrative introduction.

The map equation then minimises

$$
L(\mathsf{M}) =
  q_{\curvearrowright} H(\mathcal{Q})
  + \sum_{\boldsymbol{\imath}=1}^{m}
      p_{\boldsymbol{\imath}\circlearrowright}
      H(\mathcal{P}^{\boldsymbol{\imath}})
$$

over partitions of state nodes into modules. The map equation sums the visit
rates of the same physical node in the same module before it computes the
module codebook entropy $H(\mathcal{P}^{\boldsymbol{\imath}})$. As in
{doc}`/concepts/state-nodes-and-higher-order-flow`, this state-node aggregation is
the sole change from the first-order map equation
{cite:p}`domenico2015multilayer,edler2017higher`.
:::

## Two triangles bridged by one node

The network is the example that mapequation.org uses to document the
[multilayer input format](https://mapequation.org/infomap/formats/#InputMultilayer)
(it ships with Infomap as `examples/networks/multilayer.net`):
**five physical nodes** *i*, *j*, *k*, *l*, *m* in two layers.

- **Layer 1** contains a tight triangle: *i*, *l*, *m*.
- **Layer 2** contains a tight triangle: *i*, *j*, *k*.

Physical node *i* is the bridge: it participates in both layers. With a low
relax rate, the map equation finds two modules, {*i*, *l*, *m*} from Layer 1
and {*i*, *j*, *k*} from Layer 2. Node *i* is bi-modular: one module per layer.

```{code-cell} python
import infomap
from infomap import Network, Options, run

names = {1: "i", 2: "j", 3: "k", 4: "l", 5: "m"}

# (layer, source, target, weight): i sends weight 0.8 to its triangle
# partners and receives weight 1.0 back; the partners link with weight 1.0.
intra_links = [
    (1, 1, 4, 0.8), (1, 4, 1, 1.0), (1, 1, 5, 0.8), (1, 5, 1, 1.0),
    (1, 4, 5, 1.0), (1, 5, 4, 1.0),
    (2, 1, 2, 0.8), (2, 2, 1, 1.0), (2, 1, 3, 0.8), (2, 3, 1, 1.0),
    (2, 2, 3, 1.0), (2, 3, 2, 1.0),
]

net = Network()
for layer, src, tgt, w in intra_links:
    net.add_multilayer_intra_link(layer, src, tgt, w)

result = run(net, options=Options(multilayer_relax_rate=0.15), seed=123, num_trials=10)

state_nodes = list(result.nodes(states=True))
print(f"Modules found : {result.num_top_modules}")
print(f"Codelength    : {result.codelength:.4f} bits")
print(f"Physical nodes: {len({n.node_id for n in state_nodes})}")
print(f"State nodes   : {len(state_nodes)}")

# Guard the example: the discussion assumes two modules and a bi-modular i.
assert result.num_top_modules == 2
assert len({n.module_id for n in state_nodes if n.node_id == 1}) == 2
```

Infomap operates on six state nodes (one per physical-node–layer pair) and
finds two modules. Now inspect the per-state-node partition to see the overlap:

```{code-cell} python
print(f"{'Layer':>6}  {'Phys node':>10}  {'Module':>8}")
print("-" * 30)
for node in sorted(result.nodes(states=True), key=lambda n: (n.layer_id, n.node_id)):
    print(f"{node.layer_id:>6}  {names[node.node_id]:>10}  {node.module_id:>8}")
```

Physical node *i* appears twice, once in each layer, in a different module each
time. Nodes *l* and *m* sit only in the Layer 1 triangle's module, nodes *j*
and *k* only in the Layer 2 triangle's module. The table above shows the
module ids.

On multilayer networks you must call `result.modules(states=True)`, because each
physical node can belong to multiple modules:

```{code-cell} python
state_modules = result.modules(states=True)
print("state_id -> module_id:", state_modules)
```

You can recover the full per-layer picture from `result.nodes(states=True)`:

```{code-cell} python
from collections import defaultdict

# physical node -> list of (layer, module) pairs
phys_memberships = defaultdict(list)
for node in result.nodes(states=True):
    phys_memberships[node.node_id].append((node.layer_id, node.module_id))

print(f"{'Phys node':>10}  {'(layer, module) assignments'}")
print("-" * 45)
for pid, assignments in sorted(phys_memberships.items()):
    print(f"{names[pid]:>10}  {sorted(assignments)}")
```

Physical node *i* has two assignments; all others have one.

Now draw both layers side by side and colour each node by the module it lands
in. A shared palette and a shared layout fix each module's colour and node *i*'s
position across panels. As a result, *i* sits in the same spot in a different
colour in each layer.

```{code-cell} python
from myst_nb import glue

import matplotlib.pyplot as plt
import networkx as nx
from docs_viz import draw_partition, module_palette

# Layer triangles, and one shared layout: node i sits at the same spot (bottom
# centre) in both panels, and each layer's two partners take the same upper
# corners, so only colour and labels change between the panels.
layer_edges = {
    1: [("i", "l"), ("l", "m"), ("i", "m")],
    2: [("i", "j"), ("j", "k"), ("i", "k")],
}
pos = {"i": (0.0, -0.75),
       "l": (-0.95, 0.6), "m": (0.95, 0.6),
       "j": (-0.95, 0.6), "k": (0.95, 0.6)}

# Module assignment and flow per physical node, recorded separately per layer.
state_nodes = list(result.nodes(states=True))
module_in_layer = {
    layer: {names[n.node_id]: n.module_id for n in state_nodes if n.layer_id == layer}
    for layer in (1, 2)
}
flow_in_layer = {
    layer: {names[n.node_id]: n.flow for n in state_nodes if n.layer_id == layer}
    for layer in (1, 2)
}
colours = module_palette(
    m for layer in (1, 2) for m in module_in_layer[layer].values()
)

fig, axes = plt.subplots(1, 2, figsize=(8, 4), layout="constrained")
for ax, layer in zip(axes, (1, 2)):
    G = nx.Graph()
    G.add_edges_from(layer_edges[layer])
    draw_partition(
        G, module_in_layer[layer], ax=ax, module_colors=colours,
        with_labels=True, node_size=650, flow=flow_in_layer[layer],
        pos={n: pos[n] for n in G},
    )
    ax.set_title(f"Layer {layer}", fontsize=11)
    ax.set_xlim(-1.4, 1.4)
    ax.set_ylim(-1.15, 1.0)

fig.suptitle(
    "Physical node i is the bridge: the same node, a different module per layer",
    fontsize=12,
)
glue("fig-multilayer", fig, display=False)
plt.close(fig)
```

```{glue:figure} fig-multilayer
The two layers drawn with one shared layout, coloured by module. Physical node
*i* holds the same position in both panels but takes a different colour: the
bi-modular overlap that state nodes make possible.
```

### Relax rate sensitivity

The relax rate controls how strongly the layers couple. Low values treat each
layer nearly independently; high values merge them into a single partition.

```{code-cell} python
results = []
for r in [0.01, 0.15, 0.50, 0.90, 1.00]:
    net_r = Network()
    for layer, src, tgt, w in intra_links:
        net_r.add_multilayer_intra_link(layer, src, tgt, w)
    result_r = run(net_r, options=Options(multilayer_relax_rate=r), seed=123, num_trials=10)
    results.append((r, result_r.num_top_modules, result_r.codelength))

print(f"{'relax rate':>12}  {'modules':>8}  {'codelength':>12}")
print("-" * 36)
for r, m, cl in results:
    print(f"{r:>12.2f}  {m:>8}  {cl:>12.4f}")
```

At low relax rates the two triangle clusters remain distinct (2 modules). As
$r \to 1$ the layers fuse and the partition collapses to 1 module, the same as
running Infomap on the aggregated network. The default $r = 0.15$ is the working
value from {cite:t}`domenico2015multilayer`, who found the partition only
weakly dependent on the relax rate. Later work confirmed that the partition
stays robust across empirical multilayer networks for relax rates up to about
$r \approx 0.25$ {cite:p}`edler2017higher`.

### Node-aligned inter-layer links

Sometimes the observed coupling is a node that switches layer "in place". For
example, a person moves between the work and family contexts, or a passenger
changes airline at the same airport. In that case, supply node-aligned
inter-layer links with `add_multilayer_inter_link`; do not rely on the
relax-rate model. This is the `*Intra`/`*Inter` file form, and the bundled
{func}`infomap.datasets.multilayer_intra_inter` network is its reference
example: the same two triangles, with an inter-layer link through *i* in each
direction. The transition happens at *i*; the flow it carries continues to
*i*'s neighbours in the target layer.

```{code-cell} python
net_aligned = Network()

# Intra-layer links (same as before)
for layer, src, tgt, w in intra_links:
    net_aligned.add_multilayer_intra_link(layer, src, tgt, w)

# i switches layer in place: one inter-layer link through i each way.
net_aligned.add_multilayer_inter_link(1, 1, 2, 0.4)
net_aligned.add_multilayer_inter_link(2, 1, 1, 0.4)

result_aligned = run(net_aligned, seed=123, num_trials=10)
print(f"Modules found : {result_aligned.num_top_modules}")
print(f"Codelength    : {result_aligned.codelength:.4f} bits")

# The same construction ships with the package; the two must agree exactly.
result_pkg = infomap.run(infomap.datasets.multilayer_intra_inter(),
                         seed=123, num_trials=10)
assert result_aligned.codelength == result_pkg.codelength
```

### Fully explicit links

The most general form gives every link as a `(layer, node)` pair with
`add_multilayer_link`, including inter-layer links between *different*
physical nodes. This is the `*Multilayer` file form, and
{func}`infomap.datasets.multilayer` is its reference example: the twelve
intra-layer links from before plus four inter-layer links, from *i* to the
other layer's triangle partners.

```{code-cell} python
net_full = Network()

for layer, src, tgt, w in intra_links:
    net_full.add_multilayer_link((layer, src), (layer, tgt), w)

inter_links = [
    ((1, 1), (2, 2), 0.2),  # i in layer 1 -> j in layer 2
    ((1, 1), (2, 3), 0.2),  # i in layer 1 -> k in layer 2
    ((2, 1), (1, 4), 0.2),  # i in layer 2 -> l in layer 1
    ((2, 1), (1, 5), 0.2),  # i in layer 2 -> m in layer 1
]
for src, tgt, w in inter_links:
    net_full.add_multilayer_link(src, tgt, w)

result_full = run(net_full, seed=123, num_trials=10)
print(f"Modules found : {result_full.num_top_modules}")
print(f"Codelength    : {result_full.codelength:.4f} bits")

result_pkg = infomap.run(infomap.datasets.multilayer(),
                         seed=123, num_trials=10)
assert result_full.codelength == result_pkg.codelength
```

When you provide explicit inter-layer links, Infomap does not use the relax-rate
model; the link weights you supply fully specify the coupling. The two
construction forms take different paths, however: the typed
`add_multilayer_intra_link`/`add_multilayer_inter_link` methods build per-layer
networks that Infomap expands, while `add_multilayer_link` writes state-level
links directly. Mixing them in one network does not reproduce the file form;
pick one form per network.

### Relaxing to the same node only

Back in the relax-rate model, `multilayer_relax_to_self=True` links a relaxing
state node to its *own physical node* in the target layer. Without the option,
relaxation spreads directly to the node's out-neighbours there. The option
shrinks the state network, which matters on large networks. For a coherent
partition the flow stays the same; it can differ slightly only when a node's
target-layer neighbours split across modules:

```{code-cell} python
net_self = Network()
for layer, src, tgt, w in intra_links:
    net_self.add_multilayer_intra_link(layer, src, tgt, w)

result_self = run(net_self,
                  options=Options(multilayer_relax_rate=0.15,
                                  multilayer_relax_to_self=True),
                  seed=123, num_trials=10)

n_links_self = len(list(result_self.links()))
n_links_default = len(list(result.links()))
print(f"Modules found: {result_self.num_top_modules}")
print(f"Codelength   : {result_self.codelength:.4f} bits")
print(f"State links  : {n_links_self} (vs {n_links_default} without the flag)")

# Same flow, smaller state network.
assert abs(result_self.codelength - result.codelength) < 1e-10
assert n_links_self < n_links_default
```

### Starting the search within the layers

With many layers, most of a run goes to the simulated links between them: each
intra-layer link stands for one link per layer of its source node.
`multilayer_layerwise_start=True` starts the search without them. State nodes
first join modules of their own layer only, which the intra-layer links alone
price exactly, and the search then goes on across the layers from those modules.

The start is several times faster on networks with tens of layers, and it uses
less memory. It is a different search, so it can end in another partition. It
does well when the layers carry structure of their own and the relax rate is
low. With a relax rate of 0.5 or more and layers that are sparse or noisy it can
find a clearly worse partition, so it is off by default. It applies when Infomap
simulates the coupling by node strength without a relax limit. A run where it
does not apply, such as one with a relax limit, with given inter-layer links or
from an initial partition, warns that the option has no effect and searches as
without it:

```{code-cell} python
net_layerwise = Network()
for layer, src, tgt, w in intra_links:
    net_layerwise.add_multilayer_intra_link(layer, src, tgt, w)

result_layerwise = run(net_layerwise,
                       options=Options(multilayer_relax_rate=0.15,
                                       multilayer_layerwise_start=True),
                       seed=123, num_trials=10)

print(f"Modules found: {result_layerwise.num_top_modules}")
print(f"Codelength   : {result_layerwise.codelength:.4f} bits")

# The same modules on this small network.
assert abs(result_layerwise.codelength - result.codelength) < 1e-10
```

## API pointers

- Build multilayer input with {meth}`~infomap.Network.add_multilayer_intra_link`,
  {meth}`~infomap.Network.add_multilayer_inter_link`, and the fully general
  {meth}`~infomap.Network.add_multilayer_link` (all used above), or load a bundled
  example with {func}`~infomap.datasets.multilayer`,
  {func}`~infomap.datasets.multilayer_intra`, and
  {func}`~infomap.datasets.multilayer_intra_inter`.
- Read a multilayer run with {meth}`~infomap.Result.modules` /
  {meth}`~infomap.Result.nodes` passing `states=True` — `states=False` raises an
  {class}`~infomap.InfomapError` on higher-order networks. Each state node carries
  `.node_id` (physical), `.state_id`, `.layer_id`, `.module_id`, and `.flow`.

## Options

These engine options control the relax-rate model. Pass them via `Options`
to {func}`infomap.run` (`options=Options(...)`).
They apply when Infomap simulates the coupling. With explicit inter-layer links,
only `multilayer_relax_to_self` still has an effect. It decides whether a
node-aligned inter link attaches to the node's own copy or spreads over its
out-neighbours in the target layer:

| Option | Default | Effect |
|---|---|---|
| `multilayer_relax_rate` | `0.15` | Probability per step of relaxing to another layer |
| `multilayer_relax_limit` | `-1` | Relax only to layers at most this many layer ids away (`-1` for any layer) |
| `multilayer_relax_limit_up` | `-1` | The same cap, counting only towards higher layer ids |
| `multilayer_relax_limit_down` | `-1` | The same cap, counting only towards lower layer ids |
| `multilayer_relax_by_jsd` | `False` | Weight relaxation by neighbourhood similarity; see {doc}`/flow-models/temporal` |
| `multilayer_relax_to_self` | `False` | Relax to the node's own copy in the target layer, not to its out-neighbours; smaller state network, identical flow for coherent partitions |
| `multilayer_layerwise_start` | `False` | Start the search within each layer before it goes on across the layers; faster on many layers, another search path |

## Going deeper

- Source paper for multilayer flows {cite:p}`domenico2015multilayer`; the
  higher-order treatment in Infomap follows {cite:p}`edler2017higher`.
- The survey (§5.2) covers multilayer networks {cite:p}`smiljanic2026survey`,
  with companion notebook [5.2 Multilayer Networks.ipynb](https://github.com/mapequation/infomap/blob/master/examples/notebooks/5.2%20Multilayer%20Networks.ipynb).
