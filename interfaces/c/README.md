# The C interface

`infomap.h` is a narrow way in to the engine, for any language that can call C. It has nine
functions. Input and results are tables of typed columns, so a new option or result needs no
new function. `infomap.cpp` is the only file that knows the engine.

The Python package can run on it in place of the SWIG module, without a compiler step of its own:
`interfaces/python/src/infomap/_capi.py` calls the library with ctypes. The R package can too, and
compiles the interface with the engine, as it does the SWIG module. `interfaces/R/c_interface/` has
what R needs: `infomap_r.c` turns R vectors into columns and back, and `c_bindings.R` has the names
that the SWIG bindings have. This is a trial, to compare the two. SWIG is the default, and the
packages do not ship the library.

## Try it in Python

```bash
mkdir -p build/c
git ls-files 'src/*.cpp' interfaces/c/infomap.cpp | xargs -P 4 -I{} sh -c \
  'g++ -std=c++14 -O3 -fopenmp -fPIC -DAS_LIB -I. -Ivendor/fmt/include -Ivendor/nlohmann_json/include -c {} -o build/c/$(echo {} | tr / _).o'
g++ -shared -fopenmp build/c/*.o -o build/c/libinfomap.so
INFOMAP_BINDING=c INFOMAP_C_LIBRARY=$PWD/build/c/libinfomap.so make test-python-unit
```

Three tests fail with it, because they are about the SWIG module itself: two in
`test_package_import.py`, and `test_public_api_snapshot.py`, which lists the attribute `thisown`.

## Try it in R

```bash
python3 scripts/stage_r_package.py --binding c --out-dir build/R/c
R CMD INSTALL build/R/c
Rscript -e 'testthat::test_dir("build/R/c/tests/testthat", package = "infomap", load_package = "installed")'
```

Errors then lack the prefix `SWIG:RuntimeError`, and an object that comes from `readRDS()` gives an
error instead of a crash. `infomap_main` gives errors in place of an exit code when the library is
compiled for R (`INFOMAP_R`), as a package may not write to the standard error.

## Tables of a network

| Put | Columns (optional ones in brackets) |
| --- | --- |
| `nodes` | `node_id`, [`name`], [`weight`] |
| `state_nodes` | `state_id`, `node_id`, [`name`], [`weight`] |
| `multilayer_nodes` | `state_id`, `layer_id`, `node_id`, [`name`], [`weight`] |
| `names` | `node_id`, `name` |
| `meta_data` | `node_id`, `meta_data` |
| `links`, `removed_links` | `source_id`, `target_id`, and for `links` [`weight`] |
| `multilayer_links` | `source_layer_id`, `source_node_id`, `target_layer_id`, `target_node_id`, [`source_state_id`, `target_state_id`], [`weight`] |
| `intra_links` | `layer_id`, `source_node_id`, `target_node_id`, [`weight`] |
| `inter_links` | `source_layer_id`, `node_id`, `target_layer_id`, [`weight`] |
| `file` | `filename`, [`accumulate`] |
| `bipartite_start_id` | `node_id` |

Get: `status`, `have_links_left_out` (`weight_threshold`, `no_self_links`).

## Tables of an engine

Put: `initial_partition` (`node_id`, `module_id`, [`layer_id`]), `cluster_data_is_hard` (`value`).

| Get | Arguments |
| --- | --- |
| `status`, `summary`, `entropy_rate`, `provenance`, `names`, `state_names` | |
| `nodes`, `modules` | `level`, `states` |
| `links` | `flow` |
| `link_results` | |
| `tree` | `of` (`all`, `leaf_nodes` or `leaf_modules`), `level`, `physical` |
| `multilevel_modules` | `states` |
| `effective_num_modules` | `level` |
| `name` | `id` |
| `file` | `format`, `filename`, `states`, `level`, `flow` |
