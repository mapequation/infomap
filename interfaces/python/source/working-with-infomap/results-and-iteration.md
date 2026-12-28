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

## What the Result holds

A {class}`~infomap.Result` holds more than labels. Each node carries a flow
value, the share of the random walk that visits it. The hierarchical tree
records nested modules that a flat assignment vector cannot.

## Three layers of detail

Think of the {class}`~infomap.Result` as three concentric layers of detail.

The **outermost layer** is a handful of scalars: codelength, number of top
modules, number of levels. They answer "did it find something?" without access
to individual nodes, and are cheap to inspect, log, and compare across runs.

The **middle layer** is the partition itself, a mapping from node id to module
id. `result.modules()` returns it as a plain dict, `{node_id: module_id}`.
Anything that expects a node-colouring can consume it directly.

The **inner layer** is per-node flow. Each node's `flow` records the stationary
probability of a random walk visiting it under the best partition. High-flow
nodes are influential hubs; low-flow nodes are peripheral. This layer lets you
rank nodes within a module or build flow-weighted summaries.

`result.to_dataframe()` materialises all three layers into one tabular object you
can filter, group, merge, and export.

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

A {class}`~infomap.Result` is an immutable snapshot of one run. `run()` captures
the scalar metrics when it returns. The `Result` materialises node-level
collections lazily on first access and then caches them. The surface follows
one convention:

- **Read intrinsic results as properties** — the scalar metrics
  (`result.codelength`, `result.num_top_modules`) and the fixed label and
  per-trial tables (`result.names`, `result.state_names`, `result.codelengths`).
  There is nothing to choose, so you read them like attributes, without
  parentheses.
- **Call a method to slice, walk, or convert the partition** — either you pass a
  view (`result.modules(level=1)`, `result.nodes(states=True)`,
  `result.effective_num_modules(level)`) or you ask for a built structure
  (`result.summary()`, `result.to_dataframe()`). The two canonical levels of
  `effective_num_modules` are also exposed as the
  `result.effective_num_top_modules` / `result.effective_num_leaf_modules`
  properties.

Reading a collection-valued property like `result.names` with parentheses
raises a plain `TypeError` (`'dict' object is not callable`); drop them.

A `Result` keeps its partition when the {class}`~infomap.Network` or
{class}`~infomap.Infomap` it came from runs again. The scalar properties,
`modules()`, `multilevel_modules()`, `nodes()`, `to_dataframe()`, and the
effective module counts stay readable, so you can collect the results of a sweep
over one network and compare them afterwards. What walks the live engine does
not survive the re-run: `tree()`, `leaf_modules()`, `links()`, the file writers,
and the graph exports raise {class}`~infomap.StaleResultError` on the earlier
`Result`. Call them before the network runs again. A re-run that fails counts
too, because the engine may have reset its tree before it stopped.

A `Result` can be pickled, so a worker process can return one. The copy carries
the partition without the engine, and behaves like the `Result` of an earlier
run.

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

### Recording what produced a result

`result.provenance()` returns, as a plain `dict`, the same record the engine
writes into the `.tree` / `.clu` headers, the JSON tree and `--manifest-json`:
the engine version, the effective seed and trial counts, the canonical
configuration with its fingerprint, and the identity (`path`, `size`, `mtime`
and a whole-content `hash`) of every file the run read. A network built in
memory has no input identity, so `result.provenance()["input"]` is `None`
then; the configuration and seed are always present.

```{code-cell} python
record = result.provenance()
print(f"seed:        {record['seed']}")
print(f"config hash: {record['configFingerprint']}")
print(f"input:       {record['input']}")
```

Log it next to `result.summary()` and a published number can be re-run months
later.

`.tree`, `.ftree`, `.clu` and the JSON tree stamp *part* of this record into
the file: the version, seed, trial counts and the fingerprints, plus the input
size. The canonical configuration and the input paths live only in
`result.provenance()` and in `--manifest-json`, so a standalone tree tells you
*which* configuration and input produced it, not what they were -- keep the
manifest, or the record above, if you want to re-run from the artifact alone.

**CSV and Newick carry none of it**: a comment row breaks readers that take the
first line as the header, and Newick has no comment syntax. Ship them next to a
`.tree` or a `--manifest-json` file, or record `result.provenance()` yourself.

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
read only the eagerly captured scalars. To compare the partitions themselves,
keep the `Result` objects: each one stays readable after its network runs again.

## Pitfalls

- **A `Result` stops reading the engine when its network runs again.** Its
  partition stays readable (`modules()`, `nodes()`, `to_dataframe()`, the
  scalars), but `tree()`, `links()`, the file writers, and the graph exports
  raise on it. Write files and export graphs before you re-run.
- **Module ids carry no order or meaning.** They are stable within one run but
  arbitrary across runs; compare partitions with a metric, not id equality.
- **`modules()` returns the top level by default.** Pass `level=-1` for the
  finest level of a multilevel result.

## API pointers

All on {class}`~infomap.Result`: metrics {attr}`~infomap.Result.codelength`,
{attr}`~infomap.Result.one_level_codelength`,
{attr}`~infomap.Result.relative_codelength_savings`,
{attr}`~infomap.Result.num_top_modules`, {attr}`~infomap.Result.num_levels`;
partition accessors {meth}`~infomap.Result.modules`,
{meth}`~infomap.Result.nodes`, {meth}`~infomap.Result.to_dataframe`; and the
per-run scalar row {meth}`~infomap.Result.summary` /
{meth}`~infomap.Result.to_series`.

## Going deeper

- {doc}`/api/index` is the complete property and method reference for
  {class}`infomap.Result`.
- `options=Options(converge=True)` treats `num_trials` as a cap and stops once the
  best codelength plateaus; pair it with a high cap on networks whose degeneracy you
  have not yet characterised. The [solution-landscape tooling](https://github.com/mapequation/solution-landscape)
  follows the solution-landscape clustering approach {cite:p}`calatayud2019solution`.
- The survey (§4) covers the multilevel map equation and hierarchical community
  detection in full {cite:p}`smiljanic2026survey`.
