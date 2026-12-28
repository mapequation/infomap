---
jupytext:
  text_representation:
    format_name: myst
kernelspec:
  display_name: Python 3
  language: python
  name: python3
---

# NetworkX

{bdg-primary-line}`Workflow`

```{admonition} At a glance
:class: tip
Hand a NetworkX graph to Infomap and get communities back in the shape
NetworkX's own functions return. NetworkX can also dispatch its own
`infomap_communities` to this package, which registers as a NetworkX backend.
```

## Three ways to run Infomap on a NetworkX graph

- {func}`infomap.find_communities` returns a list of sets, like
  `louvain_communities`. Use it when the grouping is all you need.
- {func}`infomap.run` returns a {class}`~infomap.Result` with the codelength,
  the per-node flow, and the hierarchy.
- `nx.community.infomap_communities(G, backend="infomap")` keeps your code in
  NetworkX's own API and runs it on this package's engine.

All three read the graph the same way: a `DiGraph` runs with directed flow, and
the edge attribute `weight` is the link weight when it is present.
{doc}`/working-with-infomap/inputs` covers node labels, weights, and the other
input types.

## Communities in NetworkX's own shape

```{code-cell} python
import networkx as nx

import infomap

G = nx.karate_club_graph()
communities = infomap.find_communities(G, seed=123, num_trials=20)

print(f"{len(communities)} communities of sizes {[len(c) for c in communities]}")
assert nx.community.is_partition(G, communities)
```

The result is a partition in your own node labels, so it drops into NetworkX's
tooling. Here NetworkX scores it, and Infomap writes each node's module and flow
back onto the graph:

```{code-cell} python
print(f"Modularity of the partition: {nx.community.modularity(G, communities):.3f}")

infomap.find_communities(
    G, seed=123, num_trials=20, module_attribute="module", flow_attribute="flow"
)
print("Node 0: ", G.nodes[0])
print("Node 33:", G.nodes[33])

flat = infomap.find_communities(G, two_level=True, seed=123, num_trials=20)
assert sorted(map(sorted, flat)) == sorted(map(sorted, communities))
```

`find_communities` returns the top level of Infomap's hierarchy. Pass
`two_level=True` for one flat partition; on the karate club the two agree.

## The full result

When you need more than the grouping, call {func}`infomap.run` on the same
graph:

```{code-cell} python
result = infomap.run(G, seed=123, num_trials=20)

print(f"{result.num_top_modules} modules, {result.codelength:.3f} bits per step")
print(result.to_dataframe(["label", "module_id", "flow"]).head(3).to_string(index=False))
```

{doc}`/working-with-infomap/results-and-iteration` walks through the rest of
the {class}`~infomap.Result`.

## Infomap as a NetworkX backend

From the first release after 3.7, NetworkX has three map-equation functions of
its own, written in Python: `infomap_communities`, `infomap_partitions`, and
`map_equation`. This package registers as a NetworkX backend named `infomap`,
so the same three functions can run on Infomap's C++ engine instead. Nothing
needs configuring beyond having both packages installed.

```python
import networkx as nx

G = nx.karate_club_graph()

# NetworkX's own implementation
communities = nx.community.infomap_communities(G, seed=123)

# The same call on this package's engine
communities = nx.community.infomap_communities(G, seed=123, backend="infomap")

# Any other Infomap option passes through as an extra keyword
communities = nx.community.infomap_communities(
    G, seed=123, backend="infomap", markov_time=1.5
)
```

To send every call to the engine without naming the backend each time, set
`nx.config.backend_priority = ["infomap"]` once.

| NetworkX function | With `backend="infomap"` |
|---|---|
| `infomap_communities` | The two-level partition, as a list of sets. |
| `infomap_partitions` | One partition per level of the hierarchy, coarsest first. |
| `map_equation` | The two-level codelength of a partition you supply, without a search. |

NetworkX's own arguments (`weight`, `seed`, `num_trials`,
`teleportation_probability`) keep their meaning. With an older NetworkX the
backend is still registered, but NetworkX has no function to dispatch, so use
`infomap.find_communities` or `infomap.run` there.

The two implementations suit different needs. NetworkX's needs no extra
install, which fits a classroom. This package adds the options and the flow
models described in these docs, such as multilayer and memory networks, and the
full {class}`~infomap.Result`.

## For a course

[teach-infomap-with-networkx.ipynb](https://github.com/mapequation/infomap/blob/master/examples/notebooks/teach-infomap-with-networkx.ipynb)
is a self-contained lab for a network-science course. It needs only NetworkX,
Matplotlib, and SciPy, and it opens in
[Google Colab](https://colab.research.google.com/github/mapequation/infomap/blob/master/examples/notebooks/teach-infomap-with-networkx.ipynb).
For this package's own API,
[quickstart.ipynb](https://github.com/mapequation/infomap/blob/master/examples/notebooks/quickstart.ipynb)
is the notebook to start from.

## Pitfalls

- **`find_communities` and `infomap_communities` differ in depth.** NetworkX's
  `infomap_communities` is two-level by definition. `infomap.find_communities`
  returns the top of the multilevel hierarchy unless you pass `two_level=True`.
- **`result.modules()` is keyed by node id.** Pass `labels=True` to read it in
  your own node labels; `find_communities` already returns labels.
- **One trial is the default everywhere.** Raise `num_trials` for a result you
  intend to report.

## API pointers

{func}`infomap.find_communities`, {func}`infomap.run`,
{meth}`~infomap.Network.from_networkx`, and
{meth}`~infomap.Result.to_networkx`.

## Going deeper

- {doc}`/working-with-infomap/coming-from-louvain-and-leiden` translates a
  Louvain or Leiden call into Infomap, argument by argument.
- {doc}`/concepts/choosing-a-method` compares the map equation with modularity.
- Companion notebook:
  [compare-infomap-louvain-networkx.ipynb](https://github.com/mapequation/infomap/blob/master/examples/notebooks/compare-infomap-louvain-networkx.ipynb)
  runs Infomap and Louvain side by side on NetworkX graphs.
