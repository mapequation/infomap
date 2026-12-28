---
jupytext:
  text_representation:
    format_name: myst
kernelspec:
  display_name: Python 3
  language: python
  name: python3
---

# Hypergraphs

{bdg-warning-line}`Flow model`

```{admonition} At a glance
:class: tip
A hyperedge connects any number of nodes at once. Build the network with
`Network.from_hyperedges` and Infomap runs it as a multilayer network with one
layer per hyperedge, so a node can belong to several modules.
```

## Interactions among more than two nodes

A paper has several authors, a meeting several participants, and a fossil site
several species. Links between pairs lose which nodes were together. A
**hypergraph** keeps it: each paper, meeting or site is a hyperedge, a set of
nodes with a weight.

## A random walk on a hypergraph

The walker at node $u$ moves in two stages {cite:p}`eriksson2021hypergraph`:

1. It picks a hyperedge $e$ among those of $u$ with probability
   $\omega(e)/d(u)$, where $\omega(e)$ is the hyperedge weight and $d(u)$ is the
   sum of the weights of the hyperedges of $u$.
2. It picks a node $v$ in $e$ with probability $\gamma_e(v)/\delta(e)$, where
   $\gamma_e(v)$ is the weight of the node in that hyperedge and $\delta(e)$ is
   the sum of the node weights in $e$.

A **lazy** walker can pick the node it is at. A **non-lazy** walker cannot, and
the node weights of the other nodes in $e$ are normalized without it.

The same walk can be represented by a bipartite, a unipartite or a multilayer
network, and the representation changes the modules. In the **multilayer**
representation each hyperedge is a layer and each node has one state node per
hyperedge it belongs to. The visit rates are those of the other
representations, but the state nodes of a node can be in different modules.
{cite:t}`eriksson2021hypergraph` compare the representations.

## Two groups with a shared author

Four papers, given as lists of authors. Cai wrote with both groups:

```{code-cell} python
from infomap import Network

papers = {
    "paper 1": ["Ada", "Bo"],
    "paper 2": ["Ada", "Bo", "Cai"],
    "paper 3": ["Cai", "Dag", "Eli"],
    "paper 4": ["Dag", "Eli"],
}
network = Network.from_hyperedges(papers, lazy=False)
result = network.run(seed=123, num_trials=10)

print(f"Modules    : {result.num_top_modules}")
print(f"Codelength : {result.codelength:.4f} bits")
assert result.num_top_modules == 2
```

Layer `i` is hyperedge number `i`, counted from 0 in the order given:

```{code-cell} python
titles = list(papers)
modules_of = {}
for node in sorted(result.nodes(states=True), key=lambda n: (n.layer_id, n.node_id)):
    print(f"{titles[node.layer_id]}  {node.name:<4} module {node.module_id}")
    modules_of.setdefault(node.name, set()).add(node.module_id)

assert [name for name, modules in modules_of.items() if len(modules) > 1] == ["Cai"]
```

Cai is in one module through paper 2 and in the other through paper 3. Everybody
else is in one module.

## Weights

`weights` holds the hyperedge weights $\omega$. Give a hyperedge as a mapping
from node to weight to set the node weights $\gamma_e$. Here the first and last
authors of each paper weigh twice as much as the others, and paper 2 weighs
three times as much as the other papers:

```{code-cell} python
weighted = Network.from_hyperedges(
    {
        title: {
            author: 2 if author in (authors[0], authors[-1]) else 1
            for author in authors
        }
        for title, authors in papers.items()
    },
    weights={"paper 1": 1, "paper 2": 3, "paper 3": 1, "paper 4": 1},
    lazy=False,
).run(seed=123, num_trials=10)

print(f"Modules    : {weighted.num_top_modules}")
print(f"Codelength : {weighted.codelength:.4f} bits")
```

## How it maps to the multilayer model

The links within a layer give each node the hyperedge weight as its out-weight,
spread over the nodes of the hyperedge in proportion to their node weights. With
{doc}`relax rate <multilayer>` 1 the walker follows any link of its node in any
layer, which is the walk above. Teleportation goes to the state nodes in
proportion to the hyperedge weight times the node weight. When no node weight
depends on the hyperedge, those are the visit rates of the lazy walk, and
teleportation leaves them unchanged.

`from_hyperedges` therefore makes the network run with `directed`, `to_nodes` and
a `multilayer_relax_rate` of 1. You can set the options yourself in the first run.
A value equal to the engine's default counts as not set. With a relax rate below
1 the walker stays in the hyperedge it came through more often than the walk
above does.

Infomap stores the links within the hyperedges only: their number is the sum of
the squared hyperedge sizes.

## API pointers

- {meth}`~infomap.Network.from_hyperedges` builds the network.
  {attr}`~infomap.Network.node_id_to_label` maps its node ids to your labels.
- Read the result with {meth}`~infomap.Result.nodes` or
  {meth}`~infomap.Result.modules` and `states=True`, as for any
  {doc}`multilayer network <multilayer>`.

## Going deeper

- {cite:t}`eriksson2021hypergraph` derive the walks and compare the
  representations; {cite:t}`eriksson2022flow` give a longer introduction.
- The survey (§5.4) covers hypergraphs {cite:p}`smiljanic2026survey`, with
  companion notebook [5.4 Modeling Multi-body Interactions.ipynb](https://github.com/mapequation/infomap/blob/master/examples/notebooks/5.4%20Modeling%20Multi-body%20Interactions.ipynb).
