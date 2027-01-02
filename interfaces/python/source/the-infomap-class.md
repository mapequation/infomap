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

The {class}`infomap.Infomap` class builds a network with the `add_*` methods, and
its `run()` returns a {class}`~infomap.Result`. In new code, prefer
{func}`infomap.run`, and {class}`~infomap.Network` to build a network step by
step. Existing `Infomap` code keeps working, with a few
[removed accessors](#removed-accessors).
```

## When to use it

Use it when you want one configured object that you run repeatedly, or when you
maintain code written against the original API. It has the same `add_*` methods as
{class}`~infomap.Network` and gives the same results as {func}`infomap.run`.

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

The `add_*` methods return the instance, so calls can be chained:
`Infomap().add_link(0, 1).add_link(1, 2)`. An option given to `run()` replaces the
one given to `Infomap()`, for that run only
(see {doc}`/working-with-infomap/running-and-options`).

The result accessors on the instance (`im.get_modules()`, `im.codelength`,
`im.nodes`) still work, but they are **deprecated and leave in 3.0**. Read them off
the {class}`~infomap.Result` instead. Note that `im.modules` is a property, while
`result.modules()` is a method.

## Migrating to the functional API

| Task | Stateful `Infomap` | Functional / `Network` |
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

## Migrating deprecated keyword arguments

`Infomap()` and `im.run()` still take every engine option as a keyword in 2.x. All
but `seed`, `num_trials`, `two_level`, `directed`, and `markov_time` are deprecated
there and leave in 3.0. ({func}`infomap.run` and {meth}`Network.run` forward any
option to {class}`~infomap.Options`, and that stays.)

| Deprecated keyword | Where it moves |
|---|---|
| Advanced tuning options -- `regularized`, `core_loop_limit`, `flow_model`, and the like | carry them on the {class}`~infomap.Options` object: `im.run(options=Options(regularized=True))` |
| Output-artifact options -- `no_file_output`, `tree`, `clu`, `out_name` | write from the {class}`~infomap.Result` instead: `result.write_tree(path)`, `result.write_clu(path)`, or `network.write_pajek(path)` |
| Console options -- `silent`, `verbosity_level` | use logging: `infomap.enable_log()` for the engine log, and `infomap.enable_log(logging.DEBUG)` to raise its verbosity |

{doc}`/api/deprecations` has the full policy, and says when Python shows the
warnings.

## Removed accessors

The redesign dropped a few camelCase passthroughs. Their replacements:

| Removed | Use instead |
|---|---|
| `im.isBipartite()` | set {attr}`~infomap.Infomap.bipartite_start_id`; there is no separate status accessor |
| `im.setBipartiteStartId(n)` | `im.bipartite_start_id = n` (a property) |
| `im.haveMetaData()` | declare with {meth}`~infomap.Infomap.set_meta_data`; read {attr}`~infomap.Result.meta_entropy` |
| `im.numMetaDataDimensions` | Infomap supports one metadata dimension; there is no count accessor |
| `node.physicalId`, `node.stateId`, `node.layerId` | `node.node_id`, `node.state_id`, `node.layer_id` |
| `node.stateNodes` | `node.state_nodes` |
| `node.data.enterFlow`, `node.data.exitFlow` | `node.data.enter_flow`, `node.data.exit_flow` |
| `node.parent`, `node.firstChild`, `node.next` and the other links between nodes | `node.path`, the place of the node in the tree |

## See also

- {doc}`/quickstart` shows the functional API.
- {doc}`/api/infomap` is the reference for the class.
