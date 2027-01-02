# infomap

R bindings for the [Infomap](https://mapequation.org/infomap/) network
clustering algorithm. Infomap decomposes a network into modules by
optimally compressing a description of information flows on the network
using the map equation.

## Installation

Pre-built binaries, which need no compiler:

```r
install.packages(
  "infomap",
  repos = c("https://mapequation.r-universe.dev", "https://cloud.r-project.org")
)
```

From source, with Python 3 and a C++17 compiler:

```r
remotes::install_github("mapequation/infomap", subdir = "interfaces/R/infomap")
```

To install one version from source, take the address of its
`infomap_<version>.tar.gz` from the
[releases](https://github.com/mapequation/infomap/releases) and give it to
`install.packages()` with `repos = NULL`.

## Quick start

```r
library(infomap)

edges <- data.frame(
  source = c(1, 1, 2, 3, 4, 4, 5),
  target = c(2, 3, 3, 4, 5, 6, 6)
)

result <- cluster_infomap(edges, silent = TRUE, num_trials = 10)

result$codelength
result$num_top_modules
result$modules              # named integer vector: node_id -> module_id
result$nodes                # one row per node, with flow / name / module_id
```

To score a partition instead of searching for one, pass it as
`initial_partition` with `no_infomap = TRUE`. It is keyed like
`result$modules`, so this scores the result with modules 1 and 2 merged:

```r
merged <- result$modules
merged[merged == 2] <- 1
cluster_infomap(edges, initial_partition = merged, no_infomap = TRUE,
                silent = TRUE)$codelength
```

For more control, use the low-level R6 API directly:

```r
im <- Infomap(silent = TRUE, num_trials = 10)
im$add_links(list(c(1, 2), c(1, 3), c(2, 3),
                  c(3, 4),
                  c(4, 5), c(4, 6), c(5, 6)))
im$run()

im$codelength
im$num_top_modules
im$modules                # named integer vector: node_id -> module_id
as.data.frame(im)         # one row per node, with path / flow / name / module_id
```

An option given to `run()` replaces the one given to `Infomap()`, for that run only:
`im$run(num_trials = 20)`.

`?cluster_infomap` describes the function, `?Infomap` the class with its methods
and fields, and `?infomap_options` every option.

## Multilayer networks

Cluster a multilayer network with `cluster_infomap_multilayer()`. Pass a
data frame of intra-layer links (`layer`, `node_from`, `node_to`) and let
Infomap couple layers automatically via `multilayer_relax_rate`, or pass
full multilayer links (`layer_from`, `node_from`, `layer_to`, `node_to`,
optional `weight`) to set inter-layer couplings explicitly:

```r
intra <- data.frame(
  layer     = c(1, 1, 1, 2, 2, 2),
  node_from = c(1, 2, 3, 1, 2, 3),
  node_to   = c(2, 3, 1, 2, 3, 1)
)

result <- cluster_infomap_multilayer(intra, silent = TRUE, num_trials = 10)
result$codelength
result$nodes        # one row per state node, including a `layer_id` column
result$modules      # named integer vector: state_id -> module_id
```

When the links within layers and the links between them come from different
tables, use `im$add_multilayer_intra_links()` and
`im$add_multilayer_inter_links()`. See `?cluster_infomap_multilayer` and
[`example-multilayer.R`](https://github.com/mapequation/infomap/blob/master/examples/R/example-multilayer.R).

## Working with igraph

Install `igraph` to cluster its graphs. It also has a function
`cluster_infomap()`, so write which one you mean:

```r
g <- igraph::make_graph("Zachary")
result <- infomap::cluster_infomap(g, silent = TRUE, num_trials = 10)

igraph::membership(as_communities(result, g))
```

- `result$modules` is keyed as `igraph::membership()`, by vertex name when the
  graph has names. So the membership of any igraph clustering can be given as
  `initial_partition`.
- The edge attribute `weight` is used when the graph has it. Give another name as
  `weight`, or `weight = FALSE` to leave the weights out.
- The node ids in `result$nodes` are the vertex ids of igraph, which start at 1.
- A graph with the vertex attribute `phys_id` is a state network, and with
  `layer_id` too it is a multilayer network.

With the class, use `im$add_igraph(g)` and `im$as_communities(g)`. See
`?Infomap`.

## Related packages

Infomap is also a [Python package](https://pypi.org/project/infomap/) and an
[npm package](https://www.npmjs.com/package/@mapequation/infomap). They share the
C++ code in [the Infomap repository](https://github.com/mapequation/infomap).
