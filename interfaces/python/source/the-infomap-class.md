---
jupytext:
  text_representation:
    format_name: myst
kernelspec:
  display_name: Python 3
  language: python
  name: python3
---

# The stateful Infomap class

{bdg-success-line}`How-to`

```{admonition} At a glance
:class: tip

The {class}`infomap.Infomap` class is the stateful entry point: build a network
with the `add_*` verbs, then call `run()` for an immutable
{class}`~infomap.Result`. In new code, prefer {func}`infomap.run` for one-shot
use and {class}`~infomap.Network` for incremental construction. Results are
read from the `Result`, not from the instance (see
[Removed accessors](#removed-accessors)).
```

## When to use it

The functional {func}`infomap.run` and the {class}`~infomap.Network` builder
cover most needs. Reach for the stateful {class}`~infomap.Infomap` class when you
want to keep one configured object around and run it repeatedly. Also reach for
it when you maintain code written against the original API. Internally it
composes a `Network` and an `Options` over the same engine boundary. Its
building verbs and its results are thus identical to the functional path.

{func}`infomap.run` is the canonical entry point. It accepts any input --
including a prebuilt {class}`~infomap.Network` or a stateful
{class}`~infomap.Infomap` instance. This makes `net.run(**kw)` and
`im.run(**kw)` thin conveniences equivalent to `infomap.run(net, **kw)` /
`infomap.run(im, **kw)`. All three take the same keywords (the five common-tier
options directly, everything else via `options=`) and return the same
{class}`~infomap.Result`.

```{code-cell} python
from infomap import Infomap

im = Infomap(seed=123, num_trials=10)
im.add_link(0, 1)
im.add_link(1, 2)
im.add_link(2, 0)

result = im.run()          # returns an immutable Result
print(result.codelength)
print(result.modules())
```

`im.run()` returns the same {class}`~infomap.Result` the functional API returns.
Every metric and module is read from it. The readers that the class itself had
in 2.x are gone, and each raises an `AttributeError` that names its replacement:

```{code-cell} python
:tags: [raises-exception]
im.get_modules()
```

Mind the shape shift: `im.modules` was a property, while `result.modules()` is a
method.

## Migrating to the functional API

Each stateful pattern has a direct functional or `Network` equivalent:

| Task | Stateful `Infomap` in 2.x | Functional / `Network` |
|---|---|---|
| Run a graph | `im = Infomap(**opts); im.add_networkx_graph(g); im.run()` | `result = infomap.run(g, **opts)` |
| Build incrementally | `im.add_node(...)`, `im.add_link(...)`, then `im.run()` | `net = Network(); net.add_node(...); net.add_link(...)`, then `infomap.run(net)` |
| Reusable configuration | repeat the keyword arguments | `options = Options(**opts)`, then `infomap.run(g, options=options)` |
| Top-level modules | `im.get_modules()` | `result.modules()` |
| Iterate `(node_id, module_id)` pairs | `for k, v in im.modules:` | `for k, v in result.modules().items():` |
| Modules at level *k* | `im.get_modules(depth_level=k)` | `result.modules(level=k)` |
| State-node modules | `im.get_modules(states=True)` | `result.modules(states=True)` |
| Per-node flow | `for n in im.nodes: n.data.flow` | `for n in result.nodes(states=True): n.flow` (`im.nodes` iterates state nodes; plain `result.nodes()` gives physical nodes, identical for first-order networks) |
| DataFrame | `im.to_dataframe([...])` | `result.to_dataframe([...])` |
| Scalar metrics | `im.codelength`, `im.num_top_modules` | `result.codelength`, `result.num_top_modules` |
| Graph-file export | `infomap.io.export.write_graphml(graph, im, path)` | `nx.write_graphml(result.to_networkx(), path)` |

The migration has two consistent shifts. You build a network with a
{class}`~infomap.Network` (or a direct {func}`infomap.run` call) rather than on
the stateful instance. You read results through the immutable
{class}`~infomap.Result`
(see {doc}`/working-with-infomap/results-and-iteration`).

## Migrating deprecated keyword arguments

Advanced engine keywords still work on `Infomap()` and `infomap.run()` in 2.x,
but they are deprecated and leave those signatures in 3.0. Passing one directly
emits a `DeprecationWarning`, visible by default in `__main__` (PEP 565). Each
falls into one of three groups, with a recommended replacement:

| Deprecated keyword | Where it moves |
|---|---|
| Advanced tuning options -- `regularized`, `core_loop_limit`, `flow_model`, and the like | carry them on the {class}`~infomap.Options` object: `run(g, options=Options(regularized=True))` |
| Output-artifact options -- `no_file_output`, `tree`, `clu`, `out_name` | write from the {class}`~infomap.Result` instead: `result.write_tree(path)`, `result.write_clu(path)`, or `network.write_pajek(path)` |
| Console options -- `silent`, `verbosity_level` | use logging: `infomap.enable_log()` for the engine log, and `infomap.enable_log(logging.DEBUG)` to raise its verbosity |

The `options` carrier accepts an {class}`~infomap.Options` instance or a plain
mapping. It works the same on `Infomap()`, {meth}`Infomap.run`,
{meth}`Network.run`, and {func}`infomap.run` — for example
`im.run(options=Options(regularized=True))` gives the stateful builder the same
carrier. A bare keyword set to a non-default value overrides it. The common
options (`seed`, `num_trials`, `two_level`, `directed`, `markov_time`) stay on
every signature and are never deprecated.

## Removed accessors

These left `Infomap` in 3.0:

| Removed | Use instead |
|---|---|
| `im.get_modules()`, `im.codelength`, and every other reader of a result | the member of the {class}`~infomap.Result` that `im.run()` returns |
| `Infomap.from_options(options)` | `Infomap(options=options)`, or `infomap.run(graph, options=options)` |
| `im.run_with_options(options)` | `im.run(options=options)` |
| `Infomap.from_scipy_sparse_matrix(matrix)` | {meth}`Network.from_scipy_sparse_matrix <infomap.Network.from_scipy_sparse_matrix>` |
| `Infomap.from_edge_index(edge_index)` | {meth}`Network.from_edge_index <infomap.Network.from_edge_index>` |
| `im.isBipartite()` | set {attr}`~infomap.Infomap.bipartite_start_id`; there is no separate status accessor |
| `im.setBipartiteStartId(n)` | `im.bipartite_start_id = n` (a property) |
| `im.haveMetaData()` | declare with {meth}`~infomap.Infomap.set_meta_data`; read {attr}`~infomap.Result.meta_entropy` |
| `im.numMetaDataDimensions` | Infomap supports one metadata dimension; there is no count accessor |

## See also

- {doc}`/quickstart` leads with the functional API.
- {doc}`/api/infomap` is the full reference for the stateful class.
- {doc}`/api/index` covers {func}`infomap.run`, {class}`infomap.Network`,
  {class}`infomap.Result`, and {class}`infomap.Options`.
