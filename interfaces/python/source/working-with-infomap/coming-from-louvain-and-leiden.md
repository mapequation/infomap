---
jupytext:
  text_representation:
    format_name: myst
kernelspec:
  display_name: Python 3
  language: python
  name: python3
---

# Coming from Louvain or Leiden

{bdg-success-line}`How-to`

```{admonition} At a glance
:class: tip
You have a working Louvain or Leiden call. This page gives the Infomap call
that replaces it and names what behaves differently: a hierarchy instead of one
partition, Markov time instead of resolution, and codelength instead of
modularity.
```

For *when* Infomap is the better choice, see {doc}`/concepts/choosing-a-method`.
This page is about the code.

## The call that replaces yours

One network serves the whole page: a ring of twelve five-node cliques, loaded
once as a NetworkX graph and once as an igraph graph.

```{code-cell} python
import random

import igraph as ig
import networkx as nx

import infomap

G = nx.ring_of_cliques(12, 5)
g = ig.Graph.from_networkx(G)
print(f"{G.number_of_nodes()} nodes, {G.number_of_edges()} links")
```

**NetworkX.** {func}`infomap.find_communities` returns a list of sets of your
node labels, the same shape as `louvain_communities`:

```{code-cell} python
louvain = nx.community.louvain_communities(G, seed=123)
communities = infomap.find_communities(G, two_level=True, seed=123)

print(f"Louvain: {len(louvain)} groups, Infomap: {len(communities)} groups")
assert sorted(map(sorted, louvain)) == sorted(map(sorted, communities))
```

**igraph.** {func}`infomap.find_igraph_communities` returns a
`VertexClustering`, the same type as `community_leiden`:

```{code-cell} python
random.seed(123)  # python-igraph draws from the global RNG
leiden = g.community_leiden(objective_function="modularity", n_iterations=10)
clustering = infomap.find_igraph_communities(g, two_level=True, seed=123)

print(f"Leiden: {len(leiden)} groups, Infomap: {len(clustering)} groups")
assert sorted(map(sorted, leiden)) == sorted(map(sorted, clustering))
```

**Scanpy.** `infomap.tl.infomap` follows the `sc.tl` conventions and writes its
labels to `adata.obs["infomap"]`; {doc}`/workflows/scanpy` has the full
workflow.

```python
sc.tl.leiden(adata)        # before
infomap.tl.infomap(adata)  # after
```

On this network all three methods return the twelve cliques. The two helpers
return the grouping and nothing else. For the codelength, the per-node flow, and
the hierarchy, call {func}`infomap.run` and read the
{class}`~infomap.Result` it returns
({doc}`/working-with-infomap/results-and-iteration`).

## A hierarchy instead of one partition

`two_level=True` in the calls above asks for one flat partition, which is what
Louvain and Leiden return. Leave it out and Infomap returns nested levels, and
chooses how many there are:

```{code-cell} python
result = infomap.run(G, seed=123, num_trials=10)

top = result.modules()             # level 1, the coarsest
bottom = result.modules(level=-1)  # the finest
n_top, n_bottom = len(set(top.values())), len(set(bottom.values()))

print(f"{n_top} modules at the top, {n_bottom} at the bottom")
assert (n_top, n_bottom) == (6, 12)
```

The bottom level holds the twelve cliques, and the top level pairs them into
six larger modules. You did not choose a resolution to get either.
{doc}`/concepts/hierarchy-and-the-multilevel-map` explains how Infomap decides
the depth.

`find_communities` and `find_igraph_communities` return the top level. Without
`two_level=True` they return the six pairs here, not the twelve cliques.

## Resolution becomes Markov time, and runs the other way

Louvain and Leiden take a `resolution` (`resolution_parameter` in leidenalg).
Infomap's counterpart is `markov_time`. Both default to 1, and they turn in
opposite directions: a higher resolution gives more, smaller groups, while a
longer Markov time gives fewer, larger modules.

```{code-cell} python
leiden_sizes, infomap_sizes = [], []
for resolution in [1.0, 0.3, 0.1]:
    random.seed(123)
    partition = g.community_leiden(
        objective_function="modularity", resolution=resolution, n_iterations=10
    )
    leiden_sizes.append(len(partition))
    print(f"Leiden   resolution={resolution:<4}  {len(partition):>2} groups")

for markov_time in [1.0, 4.0, 8.0]:
    flat = infomap.run(G, two_level=True, markov_time=markov_time,
                       seed=123, num_trials=10)
    infomap_sizes.append(flat.num_top_modules)
    print(f"Infomap  markov_time={markov_time:<4} {flat.num_top_modules:>2} modules")

# Lowering the resolution and raising the Markov time both coarsen the result.
assert leiden_sizes[0] > leiden_sizes[-1]
assert infomap_sizes[0] > infomap_sizes[-1]
```

Reach for `markov_time` when you want one specific scale. For most questions
the multilevel default already reports the coarser and the finer grouping
together. {doc}`/working-with-infomap/running-and-options` covers the option in
detail.

## What each argument becomes

| Louvain or Leiden | Infomap | What to know |
|---|---|---|
| `resolution`, `resolution_parameter` | `markov_time` | Opposite direction. Both default to 1. |
| A flat partition | `two_level=True` | The default is the multilevel hierarchy. |
| `seed`, `random_state` | `seed` | The default is `123`, so two runs agree unless you change it. Seeds start at 1. |
| `n_iterations` | `num_trials` | Not the same thing. Leiden refines one partition again; Infomap runs independent searches and keeps the best. The default is one trial. |
| `weight="weight"` in NetworkX | `weight="weight"` | Same name and same default in `find_communities`. |
| `weights="weight"` in igraph | Nothing | An edge attribute named `weight` is used automatically. |
| A directed graph | Nothing | A `DiGraph` or a directed igraph graph runs with directed flow. |
| Modularity, higher is better | `result.codelength`, lower is better | Compare codelengths only for the same network and flow model. |
| `partition.membership` | `result.modules()` | A dict from node id to module id. Module ids start at 1. |

## Pitfalls

- **The helpers return the top of the hierarchy.** Pass `two_level=True` when
  you want the flat partition that Louvain and Leiden would give you.
- **One trial is the default.** For a result you intend to report, raise
  `num_trials` ({doc}`/working-with-infomap/running-and-options` has the rule
  of thumb).
- **An integer array of shape `(2, E)` is read as a directed edge index.** Pass
  a graph object or a list of pairs for an undirected network; see
  {doc}`/working-with-infomap/inputs`.
- **A codelength is not a modularity.** It has units of bits per step and no
  fixed range, so there is no "good" value to aim for across networks.

## API pointers

{func}`infomap.run`, {func}`infomap.find_communities`,
{func}`infomap.find_igraph_communities`, and {class}`~infomap.Result`. The
options are listed in {class}`~infomap.Options`.

## Going deeper

- {doc}`/concepts/choosing-a-method` compares the two objectives and shows a
  network where they disagree.
- {doc}`/concepts/the-map-equation` explains what the codelength measures.
- Markov time as a resolution dial for the map equation
  {cite:p}`kheirkhahzadeh2016markov`.
