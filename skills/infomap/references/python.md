# Python Workflows

Use this reference when the user works in Python, notebooks, NetworkX, python-igraph, SciPy, edge-index, AnnData, Scanpy, pandas, or graph export workflows.

## The recommended API shape (2.x, stable into 3.0)

Prefer this shape unless the user is maintaining older code:

- `infomap.run(input, *, options=None, seed=..., num_trials=..., ...)` — the one-call front door. `input` can be a NetworkX/igraph graph, a SciPy sparse matrix, a `(2, E)` edge index, a file path, or an iterable of `(u, v[, w])` links. Returns an immutable `Result`.
- `infomap.Network.from_networkx / from_igraph / from_scipy_sparse_matrix / from_edge_index / from_file` — build a network explicitly when the input needs non-default reading (a different weight attribute, explicit directedness, a state/multilayer layout), then `network.run(options=...)`.
- `infomap.Network.from_hyperedges(hyperedges, weights=..., lazy=...)` — a hypergraph as a multilayer network with one layer per hyperedge.
- `infomap.Options(...)` — a reusable dataclass-style configuration; the canonical carrier for engine options. Pass it as `infomap.run(input, options=Options(...))`.
- `infomap.Result` — the immutable result. Read scalars as **properties** (`result.codelength`, `result.num_top_modules`) and collections as **methods** (`result.modules()`, `result.nodes()`, `result.tree()`, `result.to_dataframe()`). Exceptions worth memorizing: `result.names` / `result.state_names` / `result.codelengths` are collection-valued **properties** (no parentheses — calling `result.names()` raises a plain `TypeError`, `'dict' object is not callable`). Also, `result.effective_num_modules(level)` is a scalar read as a **method** because it takes a level (unlike the property-shaped `result.effective_num_top_modules`).

The stateful `infomap.Infomap` class still works and is a fine builder for incremental construction. But read results off the `Result` that `im.run()` returns — not off the instance. Instance accessors such as `im.modules`, `im.nodes`, `im.codelength`, and `im.get_modules()` are deprecated and leave in 3.0; note also that `im.modules`/`im.nodes` are *properties* while `result.modules()`/`result.nodes()` are *methods*.

## Options and the 3.0 transition

Five options are first-class keyword arguments across `infomap.run()` / `Infomap()` / `Infomap.run()`: **`seed`, `num_trials`, `two_level`, `directed`, `markov_time`**. The functional `infomap.run()` and `Network.run()` also accept any other engine option (for example `regularized`, `flow_model`, `teleportation_probability`, `num_threads`, `multilayer_relax_rate`, `entropy_corrected`) as a bare keyword. The call forwards it to `Options`, so there is no friction for a one-off. The ~70 explicit advanced keywords on the *stateful* `Infomap()` / `Infomap.run()` signatures are pending-deprecated and move off those signatures in 3.0; `Options` is the recommended reusable, validated carrier and the parameter reference. This five-name set lives in the code, not this skill. Confirm it from `inspect.signature(infomap.run)` (the explicit keyword parameters) or the published `api/deprecations` reference rather than trusting a copied list.

```python
import infomap
from infomap import Options

result = infomap.run(
    graph,
    options=Options(regularized=True, flow_model="directed"),
    seed=123,
    num_trials=20,
)
```

Prefer `infomap.run(g, options=Options(regularized=True))` when you reuse the configuration across runs or want it validated up front; a bare `infomap.run(g, regularized=True)` is fine for a one-off.

The stateful `Infomap()` and `Infomap.run()` accept the `options=` carrier as well, not just `infomap.run()` and `Network.run()` — for example `im.run(options=Options(regularized=True))` — so the stateful builder has the same warning-free path (a bare keyword set to a non-default value still overrides the carrier). What is given to `run()` replaces what was given to `Infomap()`, for that run only.

`directed` is a direct engine kwarg only for graph, file, and link-iterable inputs. For a SciPy sparse matrix or a `(2, E)` edge index it names the *input adapter's* orientation, so `infomap.run(A, directed=True)` raises `TypeError`. Build the network explicitly with `Network.from_scipy_sparse_matrix(A, directed=True)` / `Network.from_edge_index(ei, directed=True)`, or pass `options=Options(flow_model="directed")`.

The Python API is quiet by default. Do not reach for `silent=` (also going away); to see the engine log, attach a handler to the `infomap` logger, for example `infomap.enable_log()`.

## Authority for current syntax

This skill is not the API manual. Confirm names and signatures against the installed package before you give runnable code — but read the right surface:

```python
import inspect, importlib.metadata as md
import infomap

print(md.version("infomap"))
print(inspect.signature(infomap.run))       # the functional front door
print(inspect.getdoc(infomap.Options))      # the canonical parameter reference — one clean entry per option
print(inspect.getdoc(infomap.Result))       # how to read results
```

From 2.17, `inspect.signature(infomap.Options)` lists every option with its default, and each docstring entry states its default (`num_trials` 1, `seed` 123, `multilayer_relax_rate` 0.15, …). On earlier versions read a default off an instance, for example `infomap.Options().num_trials`.

Prefer `inspect.getdoc(infomap.Options)` over `inspect.signature(infomap.Infomap)` for the parameter reference. The stateful `Infomap` and `Infomap.run` signatures still list ~70 keyword arguments whose docstrings are mostly per-parameter deprecation notes (options relocating to `Options` in 3.0), so the raw signature does not reveal which options are permanent. (The *functional* `inspect.signature(infomap.run)` is already clean — the five common keywords plus the structural `options`/`initial_partition` — so don't expect ~70 there.) `Options` lists every engine option once with a clean per-option docstring, without the ~70-way signature clutter.

Use the published Python docs at `https://mapequation.org/infomap-python-docs/` when internet access is available. If inspecting from an Infomap source checkout, verify `infomap.__file__` so Python has not imported repo-local sources by accident.

## Choose the Python entry point

- One-call partitioning from a graph, file, matrix, edge index, or link iterable: `infomap.run(input, seed=..., num_trials=...)`.
- Just the partition in the graph's own node labels: `infomap.find_communities(graph, seed=..., num_trials=...)` returns a NetworkX-style `list[set]` of node labels — not a `{node: module}` dict. Its igraph counterpart `infomap.find_igraph_communities` returns an `igraph.VertexClustering` (keyed by vertex index), not the same shape. Both accept a `trials` alias for `num_trials` and, like `run`, default to `num_trials=1` — raise it for research runs.
- Non-default input building (weights, directedness, state/multilayer): `Network.from_*(...)` then `.run(options=Options(...))`.
- Encoding node metadata: read it from a clu-format file via `Options(meta_data=..., meta_data_rate=...)`, or set it per node on the stateful builder with `im.set_meta_data(node_id, category)` (confirm the current spelling from installed help).
- Bipartite input: declare the second node type with the `Network` bipartite start id (for example `net.bipartite_start_id`); `Options(hide_bipartite_nodes=True)` projects that type out of the written `result.write_*` output.
- Export the partition attached to a graph (GraphML/GEXF and other graph-library formats): `result.to_networkx(module_attribute="infomap_module")` / `result.to_igraph(...)` attach `infomap_module`/`infomap_path`/`flow` node attributes; write with the graph library's own writer (for example `networkx.write_graphml(result.to_networkx(...), path)`). There is no native GraphML/GEXF writer, so this is the path for that capability.
- AnnData/Scanpy observation graphs: `infomap.tl.infomap(adata, key_added="infomap")` writes labels to `adata.obs[key_added]` and run metadata to `adata.uns[key_added]` (confirm the installed package exposes the helper).

## Generating code

- Prefer the functional `run(...)` returning a `Result`; read scalars as properties and collections as methods.
- Prefer `Options` for advanced options (reusable, validated, the reference); the functional `infomap.run()` / `Network.run()` also accept them as bare keywords. The five common keywords appear under *Options and the 3.0 transition* above — verify against `inspect.signature(infomap.run)`, do not re-derive from memory.
- Make runs reproducible: set `seed` (default 123) and a meaningful `num_trials` (default 1) for research runs; use `num_trials=1` for smoke tests. For a no-dependency smoke run use a bundled network, for example `infomap.run(infomap.datasets.two_triangles(), num_trials=1)`.
- Record package version, `infomap.__file__`, graph source, directed/weighted choice, seed, trials, non-default options, and output artifacts.
- For state or multilayer output, say whether results are state-level (`result.nodes(states=True)`) or physical-node-level, and preserve any label→internal-id mapping.

## Minimal pattern

```python
import infomap

result = infomap.run(graph, seed=123, num_trials=20)   # graph, file path, matrix, edge index, or links
print(result.codelength, result.num_top_modules)       # scalars: properties (no parentheses)
modules = result.modules()                              # {node_id: module_id} (method: parentheses)
df = result.to_dataframe()                              # per-node table: node_id, module_id, flow, path, name
row = result.summary()                                  # {metric: value} scalar row (one per run; keys = property names)
```

For a graph with non-integer (for example string) labels, the keys of `result.modules()` are Infomap **internal ids**, not the original labels. From 2.17, `result.modules(names=True)` returns `{name: module_id}` directly. On any version, recover labels with `result.names.get(nid, nid)` (the map is empty — an identity no-op — when labels are already integers) or the `name` column of `result.to_dataframe()`. Alternatively, use `infomap.find_communities(graph, ...)`, which returns communities keyed by the graph's own labels.

Confirm exact method names and option coverage against the installed package and published docs for the user's version; do not copy version-sensitive examples verbatim.

## Before you trust a run: names, weights, direction, trials

These four are where a run goes wrong without an error. Check each one and say in your answer what the run used.

- **Named nodes.** From 2.17, `infomap.run(links)` accepts names as link endpoints — rows of a CSV file or a DataFrame need no id table: `infomap.run(df[["origin", "destination", "passengers"]].itertuples(index=False), directed=True)`, then `result.modules(names=True)`. The builders (`Network.add_link`, `add_links`) take integer ids only; number the nodes yourself and attach names with `set_names`. On earlier versions, build the id table or go through a NetworkX graph.
- **Weights.** The NetworkX and igraph adapters read the edge attribute named `weight` and nothing else. Edges that carry their weight under another name (`passengers`, `count`, …) run **unweighted**. Name the attribute when you build the network: `infomap.Network.from_networkx(g, weight="passengers")` or `infomap.find_communities(g, weight="passengers")`. From 2.17 a `UserWarning` names the unread attribute; earlier versions are silent, so check this yourself.
- **Direction.** A NetworkX `DiGraph` or a directed igraph graph runs directed. A link list or a network file runs **undirected** unless you pass `directed=True` (or `Options(flow_model=...)`).
- **Trials.** The default is `num_trials=1`, enough to check that a run works but not to trust the partition.

From 2.17, `print(result)` ends with `flow_model=..., num_trials=..., seed=...`, and `result.flow_model`, `result.num_trials`, `result.seed` read them. On earlier versions read `result.provenance()["config"]["flow_model"]` and `result.provenance()["seed"]`.

Do not add `two_level=True` from habit. `result.modules()` gives each node its top module on any result, so a flat partition needs no option. Pass `two_level` only when the two-level solution itself is the modeling choice, and report it.

## Multilayer and state networks

Build the layers on a `Network`, run it, and read the result at **state level**: a multilayer run assigns modules to state nodes, one per (layer, node), so one physical node can be in several modules.

```python
import infomap

network = infomap.Network()
network.add_multilayer_intra_links([
    (1, 1, 2), (1, 2, 3), (1, 3, 1),    # (layer_id, source_node_id, target_node_id[, weight])
    (2, 1, 4), (2, 4, 5), (2, 5, 1),
])
result = infomap.run(network, seed=123, num_trials=20)

for node in result.nodes(states=True):
    print(node.layer_id, node.node_id, node.module_id)

table = result.to_dataframe(
    ["layer_id", "node_id", "state_id", "module_id", "flow"], states=True
)
```

- With intra-layer links only, Infomap couples the layers itself through `multilayer_relax_rate` (default 0.15). Add explicit couplings with `add_multilayer_inter_links`, or full `(layer, node) → (layer, node)` links with `add_multilayer_links`.
- `result.modules()` without `states=True` raises on a higher-order result; use `result.modules(states=True)` (keyed by state id) or the table above.
- Name the columns as in the example; that works on every version. Only the *default* differs: from 2.17, `result.to_dataframe(states=True)` without a column list adds `state_id` and `layer_id` on its own, while earlier versions return the first-order columns, in which the states of one physical node cannot be told apart.
- `node.module_id` (and the `module_id` column) is the top-level module, the first element of `node.path`. Module ids are shared across layers: the same id in two layers is the same module, so a physical node "changes module" when its states have different ids.
- That comparison depends on the coupling. With a low relax rate the layers decouple, no module spans two layers, and every node appears to change module. Check the number of modules against the number of layers before you read changes off the ids, and report the relax rate.
- `result.flow_model` reads `directed` for a network built from intra-layer links even when the links are undirected. The engine expands each link to both directions and runs the directed model, which is the undirected multilayer flow. Pass `directed=True` only when the links themselves are one-way.
- `result.modules(names=True)` is for first-order results. For names at state level use the `name` column of `result.to_dataframe(states=True)`.
- Say whether the answer is per state node or merged per physical node.

## Scoring a partition you already have

To compare a given partition with the one Infomap finds, score it on the same network and options instead of re-deriving the map equation by hand:

```python
from infomap import Options

scored = infomap.run(network, initial_partition=partition, options=Options(no_infomap=True))
found = infomap.run(network, seed=123, num_trials=20)
print(scored.codelength, found.codelength)   # lower is better; same network, same flow model
```

`partition` is `{node_id: module_id}`. With `no_infomap` nothing is optimized, so `scored.modules()` is the partition you passed and `scored.codelength` is its codelength. Use the same directedness and weights for both runs, or the two numbers are not comparable.

## Writing native output files

To write the mapequation.org native files in Python, call the writers on the `Result` (partition artifacts) or the `Network` (input serializations) — not the options:

- `result.write_tree(path)` — `.tree`
- `result.write_flow_tree(path)` — `.ftree`
- `result.write_clu(path, level=1)` — `.clu` at a chosen hierarchy level
- `network.write_pajek(path)` — Pajek serialization of the input network
- `network.write_state_network(path)` — the internal state/multilayer network

The `tree`, `ftree`, `clu`, `clu_level`, `output`, `out_name`, `no_file_output`, `print_all_trials`, and `no_overwrite` **options are inert on the Python library surface**. Setting them via `Options` writes no file and only emits a `UserWarning` (they act only through the raw `args` escape hatch together with an output directory). Write from the `Result`/`Network` instead.

## Sweeps (many runs → one table)

There is no sweep helper; users write their own loop. Do not invent one. The blessed pattern is a `Result` per run plus `result.summary()` (a `{metric: value}` dict keyed by the `Result` property names) collected into a tidy one-row-per-run `pandas.DataFrame` — the scikit-learn `pd.DataFrame(records)` idiom:

```python
import infomap, pandas as pd

records = []
for markov_time in (0.75, 1.0, 1.5):                    # or: for graph in graphs / for seed in seeds
    r = infomap.run(graph, markov_time=markov_time, seed=123, num_trials=20)
    records.append({"markov_time": markov_time, **r.summary()})   # add the swept params yourself

sweep = pd.DataFrame(records)                           # columns: markov_time + codelength, num_top_modules, ...
```

`result.to_series()` is the pandas-native single row (`pd.DataFrame([r.to_series() for r in results])`). `summary()`/`to_series()` read only the eager scalars. They omit the lazy `effective_num_*`, the per-trial `codelengths`, and `meta_codelength` — add those columns explicitly if a sweep needs them.

Do not confuse `result.summary()` (this method, on a `Result`) with `im.summary()` on the stateful `Infomap` instance. The instance method is a network/run *state card*. It works before a run and keys module counts with the short card names (`status`, `top_modules`, `levels`), not the `Result` property names. For a sweep table, always collect `Result.summary()` (`num_top_modules`, `num_levels`, …).
