---
jupytext:
  text_representation:
    format_name: myst
kernelspec:
  display_name: Python 3
  language: python
  name: python3
---

# Reading Infomap through Louvain and Leiden

{bdg-info-line}`Concept`

```{admonition} At a glance
:class: tip
Louvain and Leiden find densely connected groups. Infomap finds the groups
where flow stays. Choose Infomap when your links have a direction or carry
flow, when you want the hierarchy without choosing a resolution, or when your
data has memory, layers, or time.
```

If you already use Louvain or Leiden, you can read Infomap through the same
lens. All three partition a network, but Infomap optimises the compression of
flow where Louvain and Leiden optimise modularity. To translate an existing
call line by line, see {doc}`/working-with-infomap/coming-from-louvain-and-leiden`.

## Same job, a different objective

Louvain and Leiden are the community-detection methods most researchers meet
first. Both return a partition of your nodes just as Infomap does. This page
maps Infomap onto the concepts you already know from them.

The main difference is the objective. Louvain and Leiden
score a partition by **modularity**: whether more edges fall inside groups than a
random graph with the same degrees would predict. Infomap scores it by the **map
equation**: how few bits describe a random walk on the network under that
partition (see {doc}`/concepts/the-map-equation`).

Running both is a useful sanity check. Where the two agree, the grouping is
robust to the choice of objective; where they differ, the grouping depends on
what you mean by "community".

## What each objective optimises

**Modularity (Louvain, Leiden).** Most users run both to maximise modularity, a
static-density score against a degree-preserving null model. Standard
modularity's null model is undirected, so it ignores edge direction unless you
switch to a directed-modularity variant. Leiden is a general optimiser: it
maximises whichever quality function you give it. It also adds a refinement
step that guarantees internally connected communities, and it reaches better
optima than Louvain's greedy moves {cite:p}`traag2019leiden`. This page uses the
modularity objective for both, the most common default.

**The map equation (Infomap).** Infomap compresses a description of a random walk
({doc}`/concepts/the-map-equation`). Because the walk follows edge direction and
weight, Infomap reads structure that an undirected modularity null model does
not.

## Modularity and the map equation

The same contrast, now in formulas. Modularity for a partition $\mathsf{C}$ is

$$
Q = \frac{1}{2m} \sum_{i,j} \left[ A_{ij} - \frac{k_i k_j}{2m} \right]
\delta(c_i, c_j),
$$

where $A_{ij}$ is the adjacency matrix, $k_i$ is degree, and $m$ is the number of
edges. The map equation $L(\mathsf{M})$ is instead

$$
L(\mathsf{M}) =
  q_{\curvearrowright} H(\mathcal{Q})
  + \sum_{i} p_{\circlearrowright}^i H(\mathcal{P}^i),
$$

summed over the modules $i$ — the between-module and within-module coding costs
derived term by term in {doc}`/concepts/the-map-equation`.

:::{toggle}
**A note on the resolution limit**

Modularity has a resolution limit: it tends not to separate communities with
fewer than roughly $\sqrt{m/2}$ internal links, however cohesive they are
{cite:p}`fortunato2007resolution`. Leiden can sidestep it with a
resolution-limit-free objective such as the Constant Potts Model, or you can
tune its `resolution_parameter`. The map equation has a resolution limit too,
weaker but not absent ({doc}`/concepts/hierarchy-and-the-multilevel-map`
derives the bound); tune its scale with `markov_time` or
`preferred_number_of_modules`. These are properties of the objectives, not
verdicts on them.
:::

## One network under each objective

Here is one clearly structured network partitioned by all three methods.

```{code-cell} python
import networkx as nx
import infomap
import igraph as ig
import random

# Four well-separated groups by construction. Sampling with Python's `random`
# keeps the graph identical across NetworkX versions.
rng = random.Random(123)
n_groups, n_per = 4, 12
g = nx.Graph()
g.add_nodes_from(range(n_groups * n_per))
for i in range(n_groups * n_per):
    for j in range(i + 1, n_groups * n_per):
        p = 0.7 if i // n_per == j // n_per else 0.05
        if rng.random() < p:
            g.add_edge(i, j)

# Infomap: compress the flow
result = infomap.run(g, two_level=True, seed=123, num_trials=10)
infomap_mods = result.modules()

# Louvain and Leiden: maximise modularity
louvain = nx.community.louvain_communities(g, seed=123)
louvain_mods = {n: c for c, comm in enumerate(louvain) for n in comm}

ig_g = ig.Graph(edges=list(g.edges()), n=g.number_of_nodes(), directed=False)
random.seed(123)  # python-igraph draws from the global RNG
leiden = ig_g.community_leiden(objective_function="modularity", n_iterations=10)
leiden_mods = {n: m for n, m in enumerate(leiden.membership)}

print(f"Infomap (flow):        {len(set(infomap_mods.values()))} groups")
print(f"Louvain (modularity):  {len(louvain)} groups")
print(f"Leiden  (modularity):  {len(leiden)} groups")
```

```{code-cell} python
import matplotlib.pyplot as plt
from myst_nb import glue
from docs_viz import draw_partition

fig, axes = plt.subplots(1, 3, figsize=(11, 3.6), layout="constrained")
for ax, (name, mods) in zip(
    axes,
    [("Infomap (flow)", infomap_mods),
     ("Louvain (modularity)", louvain_mods),
     ("Leiden (modularity)", leiden_mods)],
):
    draw_partition(g, mods, ax=ax)
    ax.set_title(name, fontsize=11)
fig.suptitle("The same network under each objective", fontsize=12)
glue("fig-choosing-a-method", fig, display=False)
plt.close(fig)
```

```{glue:figure} fig-choosing-a-method
One network partitioned by each objective; the group counts print above.
Colours identify groups within a panel, not across panels.
```

On well-separated, undirected structure like this the two objectives agree,
which is the common case. Compressing the flow and maximising within-group
density pick out the same groups.

## Where the objectives differ

Infomap's answer differs from a modularity partition in two situations:

- **Directed flow.** Infomap follows edge direction; the standard modularity null
  model does not. Take a network with real flow asymmetry: a citation cascade,
  or a web subgraph that mostly *sends* links one way. There the random walk
  concentrates where undirected edge density alone does not. A directed Infomap
  run therefore reads the structure differently {cite:p}`rosvall2008maps`.
- **Scale.** The two objectives have different resolution limits (see the toggle
  above). On a network with many small groups, they need not agree on how finely
  to divide it. Neither is more correct; they optimise different things.

These are the two places where "community by flow" and "community by density"
genuinely mean different things; knowing your network tells you which to trust.

## When direction decides the groups

A small citation network shows the first case. Four fields of four papers each
cite within their own field. Six review papers each cite every paper in two
fields, and each review is cited once.

```{code-cell} python
import itertools

fields = [range(0, 4), range(4, 8), range(8, 12), range(12, 16)]
reviews = {(0, 1): [16, 17, 18], (2, 3): [19, 20, 21]}

citations = nx.DiGraph()
for field in fields:
    citations.add_edges_from(itertools.permutations(field, 2))
# One citation from each field to the next keeps the network connected.
for a, b in [(0, 1), (1, 2), (2, 3), (3, 0)]:
    citations.add_edge(fields[a][0], fields[b][1])
# Each review cites every paper in two fields and is cited by one paper.
for (a, b), papers in reviews.items():
    for k, review in enumerate(papers):
        citations.add_edges_from((review, paper) for paper in [*fields[a], *fields[b]])
        citations.add_edge(fields[a][k], review)

# Infomap follows the direction of a DiGraph
flow_result = infomap.run(citations, two_level=True, seed=123, num_trials=10)
flow_mods = flow_result.modules()

# The same links with the direction removed
links = citations.to_undirected()
no_direction = infomap.run(links, two_level=True, seed=123, num_trials=10)

density = nx.community.louvain_communities(links, seed=123)
density_mods = {n: c for c, comm in enumerate(density) for n in comm}

ig_links = ig.Graph(edges=list(links.edges()), n=links.number_of_nodes(), directed=False)
random.seed(123)
leiden_links = ig_links.community_leiden(objective_function="modularity", n_iterations=10)

print(f"Infomap, directed:      {flow_result.num_top_modules} groups")
print(f"Infomap, no direction:  {no_direction.num_top_modules} groups")
print(f"Louvain (modularity):   {len(density)} groups")
print(f"Leiden  (modularity):   {len(leiden_links)} groups")

review_flow = sum(n.flow for n in flow_result.nodes() if n.node_id >= 16)
print(f"Share of the flow that visits the six reviews: {review_flow:.0%}")

assert flow_result.num_top_modules == 4
assert no_direction.num_top_modules == len(density) == len(leiden_links) == 2
```

```{code-cell} python
flow = {n.node_id: n.flow for n in flow_result.nodes()}
pos = nx.spring_layout(links, seed=123)

fig, axes = plt.subplots(1, 2, figsize=(8, 3.8), layout="constrained")
draw_partition(citations, flow_mods, ax=axes[0], flow=flow, pos=pos)
axes[0].set_title("Infomap, following direction", fontsize=11)
draw_partition(links, density_mods, ax=axes[1], pos=pos)
axes[1].set_title("Louvain, counting links", fontsize=11)
glue("fig-choosing-a-method-directed", fig, display=False)
plt.close(fig)
```

```{glue:figure} fig-choosing-a-method-directed
The citation network under each objective. In the left panel a node's area
shows its flow: the reviews are the small nodes.
```

Counted as links, each pair of fields and its reviews is one dense block, so
Louvain and Leiden return two groups. Followed as flow, the reviews matter
little: almost nothing cites them, so a random walker rarely reaches them and
their many citations carry little flow from one field to the other. Flow stays
within each field, and Infomap returns the four fields, with each review in the
field that cites it. Remove the direction and Infomap also returns two groups,
so the difference comes from what the links mean, not from the search.

## API pointers

{func}`infomap.run` returns an immutable {class}`~infomap.Result` (pass
`directed=True` for directed flow, `two_level=True` for a flat partition).
{func}`infomap.find_communities` and {func}`infomap.find_igraph_communities`
return NetworkX- and igraph-native cluster objects. An Infomap result then drops
into those libraries' own tooling alongside Louvain and Leiden.

## Going deeper

- {doc}`/concepts/the-map-equation` derives why Infomap minimises description
  length rather than maximising modularity.
- Companion notebooks:
  [compare-infomap-louvain-networkx.ipynb](https://github.com/mapequation/infomap/blob/master/examples/notebooks/compare-infomap-louvain-networkx.ipynb)
  and
  [compare-infomap-louvain-leiden-igraph.ipynb](https://github.com/mapequation/infomap/blob/master/examples/notebooks/compare-infomap-louvain-leiden-igraph.ipynb)
  show the side-by-side workflow with NetworkX and igraph.
- {cite:t}`traag2019leiden` introduces Leiden and shows Louvain can return
  internally disconnected communities.
- {cite:t}`fortunato2007resolution` is the original proof of modularity's
  resolution limit.
- The map equation versus modularity on flow and non-flow networks
  {cite:p}`rosvall2008maps`.
- The survey (§3) treats the two objectives side by side {cite:p}`smiljanic2026survey`.
