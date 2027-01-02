# Architecture

This document describes the ownership boundaries for Infomap's maintained
surfaces. Use it to answer three questions quickly:

1. Which file is the source of truth?
2. Which outputs are generated?
3. Which surfaces are public versus internal-supported?

## Runtime authority

`src/` is the only authority for Infomap runtime behavior:

- algorithm and optimization behavior
- parsing and file IO semantics
- CLI option semantics and output formats
- metadata exposed to wrappers and tests

The CLI, Python package, R package, JavaScript worker, tests, and Docker
images are all projections of this core. They must not redefine
runtime behavior independently.

## Layers of the core

Each folder in `src/` is a layer, and a file may include only its own layer and
those below it. `scripts/check_layers.py` checks it. From the bottom up:

| Folder      | What it has                                                      |
| ----------- | ---------------------------------------------------------------- |
| `utils`     | logging, formatting, random numbers and arithmetic               |
| `config`    | options and settings                                             |
| `network`   | reading of input, and the links of the network                   |
| `flow`      | the flow of a random walker on the nodes and links               |
| `core`      | the data that a search works on                                  |
| `objective` | the map equation and its variants                                |
| `search`    | the search for the partition with the shortest codelength        |
| `output`    | the files that a run writes                                      |
| `run`       | a run from input to output: its trials, its result and its log   |

## A run from input to output

`src/Infomap.h` has the class that a C++ program uses, and that the Python and R
packages have as their engine. It holds the settings, the network and the partition
of the last run. Its `run()` hands the work to a `RunSession`, and each step gives
the next one a value:

1. `Network` has what was read or added: the nodes, the links, and the layers, which
   a run expands to state nodes. The flow of a run is not written into it.
2. `flow::calculateFlow()` reads the network and returns a `NetworkFlow`, with the flow
   by the index of the nodes and the order of the links. It is of the network as it was
   then. When links or nodes are added or removed after the run, the link flow reads as
   zero until the next run.
3. The trials search with that flow. The best one leaves its modules in a
   `PartitionTree`.
4. `PartitionResult` is a view of the tree, the network and the record of the run. The
   files of a run are written from it. `run/ResultTables.h` makes the node tables of
   the Python and R packages from it, and their link tables from the network and its flow.

## The two search engines

There are two engines for the search. They share all the other parts: the input,
the flow, the options, the trials and the output.

- The **tree engine** is the default. It moves the nodes of a tree (`InfoNode`)
  between modules. A node has only what the search reads all the time. The rest of
  what a leaf node has, such as its ids, is in lists in `ModuleTree`, by its number.
  The output and the interfaces read a node with all of it as a `ResultNode`.
- The **columnar engine** is used with `--columnar`. It has the units of each
  level in arrays, one for each property.

Their files are in `src/search/tree` and `src/search/columnar`. Neither includes a
file of the other. What both use, or what starts them, is in `src/search` itself.

|                  | Tree engine                                   | Columnar engine                              |
| ---------------- | --------------------------------------------- | -------------------------------------------- |
| Data             | `PartitionTree` of `InfoNode`                 | `ColumnarStack` of `ColumnarLevel`           |
| Objective        | one class for each variant (`*MapEquation`)   | `ColumnarMapEquation` and any number of terms added to it (`*Correction`) |
| Moves of nodes   | `Optimizer`                                   | `ColumnarMoveLoop`                           |
| Two levels       | `TwoLevelSearch`                              | `ColumnarTwoLevel`                           |
| More levels      | `HierarchicalSearch`, `SuperModules`, `RecursiveSearch` | `ColumnarHierarchy`, `HierarchyGrowth`, `HierarchyTuner` |
| Levels taken out | `ModulePruning`                               | `LevelDissolution`                           |
| After the trials | -                                             | `ColumnarPostProcessing`                     |

They meet in two places:

- `PartitionTree` is the partition of a trial with either engine: the leaf nodes,
  the modules, the objective and the codelength. `PartitionSearch` has one and
  moves its nodes. `ColumnarSearch` makes its result into such a tree. What comes
  after the search reads the tree only, so it is the same for both.
- `RunSession` runs the trials with a `SearchEngine`, and does not know which one it
  has. `makeSearchEngine()` picks it. What the columnar engine keeps between the trials
  is in `ColumnarRun`. A run with `--meta-data-encoding` searches another flow than that of
  the network: `MetaDataEncodingRun` makes the coded flow a leaf level of its own and
  searches it with the two-level search of the columnar engine.

An objective of the tree engine says itself what it needs from the search, in functions
of `MapEquationBase`: which settings and input it supports, what the leaf nodes have to
hold besides their flow, and whether to start from modules for a simpler objective. The
search asks, and does not know which objective it has. Only `makeOptimizer()` does, which
picks it.

The engines search in different ways and can find different partitions, but with
the same objective they have to give the same partition the same codelength. A
change of a term in the objective is therefore a change in both.
`test/cpp/test_columnar_partition.cpp` compares them, and
`test/cpp/columnar_contract.cmake` runs many of the C++ tests with both.

The objective is not the same in two cases:

- when options are combined. The columnar engine adds up the terms of all of them.
  The tree engine has the terms of the class that it picks, and a run warns about
  an option that then has no effect. Metadata on a network with state nodes, for
  example, is scored without the codebooks for physical nodes.
- with `--non-redundant`, which only the columnar engine has.

## Supported surfaces

Public-supported:

- CLI binary (`Infomap`)
- Python package (`infomap`)
- R package (`infomap` on r-universe)
- JavaScript worker package (`@mapequation/infomap`)
- React hook subpath (`@mapequation/infomap/react`)
- published Python documentation site

Internal-supported:

- secondary Docker images used for compatibility or maintainer workflows

Internal-supported means the surface still matters and maintainers keep it
building, but it is not a primary public contract for release planning.

## Source-of-truth rules

- `src/`
  - runtime semantics, option behavior, output semantics, and C++ APIs
- `README.rst`
  - repository landing-page text and the landing-page content reused in the
    generated Python docs
- `interfaces/python/source/`
  - Python docs source beyond the landing page
- `interfaces/js/README.md`
  - README source for the public npm package
- `interfaces/js/generated/`
  - tracked metadata consumed by the JS package build
- `interfaces/R/infomap/`
  - hand-maintained R package skeleton (`DESCRIPTION`, `R/` source,
    `tests/`, `man/` Rd files, `configure*`, `bootstrap.R`)
- `interfaces/R/generated/`
  - tracked SWIG-generated R wrapper outputs (`infomap.R`,
    `infomap_wrap.cpp`); regenerated by `make build-r-swig` and verified
    by `make test-r-swig-freshness`
- `interfaces/swig/`
  - SWIG interface files shared by the Python and R bindings. They declare
    each function that the two packages use, and include no header in `src/`
- `ARCHITECTURE.md`, `BUILD.md`, `RELEASING.md`, `AGENTS.md`,
  `CONTRIBUTING.md`, `SECURITY.md`, and `CODE_OF_CONDUCT.md`
  - hand-maintained maintainer, contribution, and governance documentation
- `test/fixtures/`
  - shared regression inputs and expected outputs for tests

Generated outputs must always have a clear generator and verification path.
They are not hand-maintained source files.

For the Python docs site:

- `make build-docs` builds the Sphinx site into `docs/`. The output is not
  tracked in the repo. PRs verify the build via the `docs` job in
  `.github/workflows/ci.yml`. A release starts a build in the
  `mapequation/infomap-python-docs` repository, which publishes the site.

## Build ownership

The repository intentionally uses several tools, each with a narrow role:

- `make`
  - primary maintainer entry point for builds, packaging, and common verification
- `cmake`
  - C++ tests and instrumentation builds
- `swig`
  - Python and R wrapper generation layer
- `rollup` and `em++`
  - JavaScript worker packaging layer

If a change touches multiple build surfaces, keep the policy aligned across
them instead of re-encoding the same logic separately.

## Documentation expectations

- `README.rst` is the main general-purpose README in this repository
- `interfaces/js/README.md` is the npm-package README
- `interfaces/R/infomap/README.md` is the R-package README distributed
  with the package on r-universe
- `BUILD.md` describes local maintainer build and verification commands
- `RELEASING.md` describes the release flow
- `AGENTS.md` captures repo-local working rules for small, safe changes
- `CONTRIBUTING.md` describes the maintainer-led contribution policy
- `SECURITY.md` describes vulnerability reporting
- `CODE_OF_CONDUCT.md` describes community conduct expectations

When documents disagree, update the owning source rather than the generated
output.

## Docker support policy

Docker remains supported, but not every image has the same role.

Supported images:

- CLI image (`docker/infomap.Dockerfile`)
- notebook image (`docker/notebook.Dockerfile`)

Internal-supported images:

- Python build/test image (`docker/python.Dockerfile`)
- Ubuntu compatibility image (`docker/ubuntu.Dockerfile`)

Supported images must stay aligned with the current Make-based workflows and
retain smoke coverage in CI.
