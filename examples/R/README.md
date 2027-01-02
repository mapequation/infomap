# Infomap R examples

Each script runs on its own. Install the
[`infomap`](../../interfaces/R/infomap/README.md#installation) package first, or
install it from the working tree, with Python 3 and a C++17 compiler:

```sh
make dev-r-install
```

## Run the examples

```sh
Rscript examples/R/example-minimal.R
Rscript examples/R/example-igraph.R       # also requires `igraph`
Rscript examples/R/example-multilayer.R
```

`example-minimal.R` constructs a small directed network programmatically and
prints the resulting partition. `example-igraph.R` shows how to import an
existing `igraph` graph and convert the result back into an
`igraph::communities` object. `example-multilayer.R` clusters a two-layer
network with `cluster_infomap_multilayer()` and the lower-level
`add_multilayer_intra_link()` / `add_multilayer_inter_link()` R6 API.
