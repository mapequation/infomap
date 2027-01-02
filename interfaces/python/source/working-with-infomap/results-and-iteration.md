---
jupytext:
  text_representation:
    format_name: myst
kernelspec:
  display_name: Python 3
  language: python
  name: python3
---

# Reading the result

{bdg-success-line}`How-to`

```{admonition} At a glance
:class: tip
`infomap.run` returns an immutable {class}`~infomap.Result`: summary statistics
as properties, per-node assignments through `modules()` and `nodes()`, and
tabular output through `to_dataframe()`.
```

## Three layers of detail

- **The numbers of the run**: codelength, number of top modules, number of levels.
  They are cheap to read, log, and compare.
- **The partition**: `result.modules()` gives `{node_id: module_id}` as a plain dict.
- **The flow of each node**: the share of the random walk that visits it. It lets you
  rank the nodes of a module, or weigh a summary by flow.

`result.to_dataframe()` has the partition and the flow in one table.

## Why more than one trial

The {class}`~infomap.Result` reports the best (lowest-codelength) partition
across the `num_trials` independent searches. One run is fine for exploration,
but a single trial can settle in a local minimum, so results you publish or act
on warrant more. See
{doc}`Running Infomap </working-with-infomap/running-and-options>` for why and
the full `num_trials` rule of thumb. The rest of this chapter is about *reading
and comparing* the partition you get back.

:::{toggle}
**The solution landscape and degeneracy**

Even for networks with clear community structure, Infomap produces a cloud of
near-optimal partitions with similar codelengths but meaningfully different node
assignments {cite:p}`calatayud2019solution`. The variance of that
cloud grows as community structure weakens (higher mixing parameter $\mu$ in LFR
benchmarks). For networks with $\mu \le 0.2$, 50 trials are usually enough for the
solution landscape to be "complete", so further trials rarely reveal a different
partition. Noisier networks can need 200 to 1000 trials. If you need to
characterise the degeneracy rather than just find the best partition, consider
the dedicated [solution-landscape tooling](https://github.com/mapequation/solution-landscape).
:::

## Reading a karate-club result

The examples below use the Zachary karate club graph, a 34-node network with
well-known community structure.

### Run Infomap

```{code-cell} python
import networkx as nx
import infomap
import pandas as pd

g = nx.karate_club_graph()

result = infomap.run(g, two_level=True, seed=123, num_trials=10)
```

### The Result object

A {class}`~infomap.Result` does not change after the run. It follows one convention:

- **The results of the run are properties**: the numbers (`result.codelength`,
  `result.num_top_modules`) and the tables of names and trials (`result.names`,
  `result.state_names`, `result.codelengths`). Read them without parentheses.
- **What selects, walks, or converts the partition is a method**:
  `result.modules(level=1)`, `result.nodes(states=True)`, `result.to_dataframe()`.

A `Result` stays as it was when the {class}`~infomap.Network` or
{class}`~infomap.Infomap` it came from runs again, so you can collect the results
of a sweep over one network and compare them afterwards. Each one keeps the tree
of its run in memory. For many runs of a large network, keep `modules()` or
`summary()` instead.

The links belong to the network. Once it has changed, `links()`, the file
writers, and the graph exports raise {class}`~infomap.StaleResultError`. A
multilayer network also changes when it runs with another relax rate or flow
model, which give it other links.

A `Result` can be pickled, so a worker process can return one. The copy carries
the partition without the engine, so those methods raise on it, and so do
`tree()` and `leaf_modules()`.

### Summary statistics

The most useful summary properties are available immediately:

```{code-cell} python
print(f"Codelength:          {result.codelength:.4f} bits/step")
print(f"One-level baseline:  {result.one_level_codelength:.4f} bits/step")
print(f"Compression gain:    {result.relative_codelength_savings * 100:.1f}%")
print(f"Top-level modules:   {result.num_top_modules}")
print(f"Hierarchy levels:    {result.num_levels}")
```

`result.codelength` is the map equation value $L(\mathsf{M}^*)$ for the best
partition found. `result.one_level_codelength` is the cost with all nodes in a
single module, the natural baseline for judging how much structure Infomap found.
`result.relative_codelength_savings` gives the fractional gap between the two; a
larger number means stronger, more compressible community structure.

`result.num_top_modules` is the number of top-level modules.
`result.num_levels` is the depth of the hierarchical tree (its deepest branch, on a ragged tree); a value of 2 means one
level of modules above the leaves, the standard two-level result.

(recording-what-produced-a-result)=
### Recording what produced a result

`result.provenance()` returns what you need to run it again, as a plain `dict`: the
engine version, the seed and the number of trials, the configuration with its
fingerprint, and the path, size, modification time, and hash of every file that was
read. For a network built in memory, `result.provenance()["input"]` is `None`.

```{code-cell} python
record = result.provenance()
print(f"seed:        {record['seed']}")
print(f"config hash: {record['configFingerprint']}")
print(f"input:       {record['input']}")
```

The `.tree`, `.ftree`, `.clu`, and JSON files have part of this record: the version,
the seed, the number of trials, the fingerprints, and the size of the input. They tell
*which* configuration and input made them, but not what these were. CSV and Newick files
have nothing of it, because neither format has room for a comment. Keep
`result.provenance()`, or the file from `--manifest-json`, next to what you publish.

### Getting assignments: `modules()`

```{code-cell} python
modules = result.modules()   # {node_id: top-level module_id}

print(f"Type:  {type(modules)}")
print(f"First 8 entries: {dict(list(modules.items())[:8])}")
print(f"Unique modules: {sorted(set(modules.values()))}")
```

Module ids are positive integers with no guaranteed ordering, but the numbering
is stable across calls for the same run.

For hierarchical results with more than two levels, pass `level=k` to slice the
tree at level $k$. Level 1 gives top modules; level 2 gives sub-modules, and so
on down to the finest module level, `result.num_levels - 1` (the leaf nodes
themselves occupy the last level).

```{code-cell} python
# Three clusters, each with three dense sub-communities.
g_hier = nx.Graph()
for cluster in range(3):
    for sub in range(3):
        base = cluster * 30 + sub * 10
        for i in range(base, base + 10):
            for j in range(i + 1, base + 10):
                g_hier.add_edge(i, j)
        g_hier.add_edge(base, cluster * 30 + ((sub + 1) % 3) * 10)
    g_hier.add_edge(cluster * 30, ((cluster + 1) % 3) * 30)

result_hier = infomap.run(g_hier, seed=123, num_trials=10)

print(f"Hierarchy levels: {result_hier.num_levels}")
top_mods = result_hier.modules(level=1)
sub_mods = result_hier.modules(level=2)
print(f"Top-level modules (level 1): {sorted(set(top_mods.values()))}")
print(f"Sub-modules      (level 2): {sorted(set(sub_mods.values()))}")
```

### Iterating over nodes

When you need flow alongside module membership, iterate over `result.nodes()`.
Each node is an immutable view; the attributes you reach for most are `node_id`,
`module_id`, and `flow`, alongside `path`, `name`, and `layer_id`. See
{class}`~infomap.TreeNode` for the full set (including `state_id`, `state_name`,
`depth`, `child_index`, and `modular_centrality`).

```{note}
`result.nodes()`, `result.links()`, and `result.tree()` return **single-use
iterators** — wrap one in `list(...)` if you need to reuse, index, or `len()` it.
`result.modules()` and `result.to_dataframe()` return a materialized dict /
DataFrame, so they are reusable.
```

```{code-cell} python
print(f"{'node_id':>8}  {'module_id':>10}  {'flow':>10}")
print("-" * 35)
for node in result.nodes():
    print(f"{node.node_id:>8}  {node.module_id:>10}  {node.flow:>10.6f}")
```

`flow` is the stationary visit probability described above; see
{doc}`/concepts/flow-and-random-walks` for how Infomap computes it.

### Converting to a pandas DataFrame

`result.to_dataframe()` is the most convenient entry point for downstream
analysis. Pass the columns you want; valid names include `node_id`, `module_id`,
`flow`, `path`, and `name`.

```{code-cell} python
df = result.to_dataframe(columns=["node_id", "module_id", "flow", "path"])
print(f"Shape: {df.shape}")
df.head(8)
```

The `path` column encodes position in the hierarchical tree as a tuple. For a
two-level result each path is `(top_module_id, position_in_module)`. For deeper
hierarchies the tuple grows accordingly, and its first element is the top-level
module.

With the DataFrame in hand, per-module summaries are a single `groupby`:

```{code-cell} python
module_summary = (
    df.groupby("module_id", as_index=False)
    .agg(
        nodes=("node_id", "count"),
        total_flow=("flow", "sum"),
    )
    .sort_values("total_flow", ascending=False)
    .reset_index(drop=True)
)
module_summary
```

`total_flow` is the fraction of the random walk that flows through each module.
Modules with high total flow are the dominant structural features; modules with
low flow are peripheral communities that the walker rarely visits.

### Visualising the partition

`draw_partition` is a small helper that ships with these docs (in
`_ext/docs_viz.py`), not part of the `infomap` package; see
{doc}`visualizing-and-exporting` for the full treatment of plotting and export.

```{code-cell} python
import matplotlib.pyplot as plt
from myst_nb import glue

from docs_viz import draw_partition

flow = dict(zip(df["node_id"], df["flow"]))
fig = draw_partition(g, modules, flow=flow)
glue("fig-results-and-iteration", fig, display=False)
plt.close(fig)
```

```{glue:figure} fig-results-and-iteration
The example network coloured by the modules read off the result. The same
assignment feeds the DataFrame and the per-node iteration above; marker area
scales with each node's flow.
```

The layout respects the network's edge structure: tightly connected nodes appear
close together, and the colour boundaries show where the random walk crosses
between modules.

### Comparing trials and inspecting degeneracy

Infomap runs `num_trials` independent searches and keeps only the best partition.
To inspect how consistent the result is, run several single-trial searches from
different seeds and compare their codelengths:

```{code-cell} python
codelengths = [
    infomap.run(g, two_level=True, seed=seed, num_trials=1).codelength
    for seed in range(1, 11)
]

print("Codelengths across 10 single-trial runs:")
print(f"  min:    {min(codelengths):.6f}")
print(f"  max:    {max(codelengths):.6f}")
print(f"  range:  {max(codelengths) - min(codelengths):.6f}")
print(f"Best (10-trial run): {result.codelength:.6f}")
```

A tight spread means most trials recover the same strong community structure. A
wide spread, or a best-of-10 value below the single-trial minimum, signals a
degenerate solution landscape that warrants more trials. The karate club's
community structure is pronounced enough that every trial finds the same
codelength; large noisy networks spread wider.

### Collecting a sweep into a table

Sweeps over parameters or networks are the common case: vary a knob, keep the
per-run metrics. {meth}`~infomap.Result.summary` returns those scalars as a
plain dict whose keys match the `Result` property names, so each run drops
straight into a one-row-per-run `pandas.DataFrame`. Add your own
swept-parameter columns alongside:

```{code-cell} python
records = []
for markov_time in (0.75, 1.0, 1.5):
    r = infomap.run(g, markov_time=markov_time, seed=123, num_trials=10)
    records.append({"markov_time": markov_time, **r.summary()})

sweep = pd.DataFrame(records)
sweep[["markov_time", "codelength", "num_top_modules", "num_levels"]]
```

The same shape covers a sweep over several networks (add a `network` column). It
also covers repeated seeds: add a `seed` column, then
`sweep.groupby("markov_time").agg(...)` reduces trials to a mean and spread.
{meth}`~infomap.Result.to_series` is the pandas-native single row, so
`pandas.DataFrame([r.to_series() for r in results])` builds the same table. Both
read only the numbers of the run. To compare the partitions themselves, keep the
`Result` objects.

## Pitfalls

- **Module ids carry no order or meaning.** They are stable within one run but
  arbitrary across runs; compare partitions with a metric, not id equality.
- **`modules()` returns the top level by default.** Pass `level=-1` for the
  finest level of a multilevel result.

## API pointers

{class}`infomap.Result`, {meth}`~infomap.Result.modules`,
{meth}`~infomap.Result.nodes`, {meth}`~infomap.Result.to_dataframe`,
{meth}`~infomap.Result.summary`, and {meth}`~infomap.Result.provenance`.

## Going deeper

- `options=Options(converge=True)` treats `num_trials` as a cap and stops once the
  best codelength plateaus; pair it with a high cap on networks whose degeneracy you
  have not yet characterised. The [solution-landscape tooling](https://github.com/mapequation/solution-landscape)
  follows the solution-landscape clustering approach {cite:p}`calatayud2019solution`.
- The survey (§4) covers the multilevel map equation and hierarchical community
  detection in full {cite:p}`smiljanic2026survey`.
