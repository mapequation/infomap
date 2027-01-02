# Architecture

This document says which file is the source of truth, which files are generated, how the
C++ core is built up, and which packages and images we support.

## Runtime authority

`src/` is the only authority for Infomap runtime behavior:

- algorithm and optimization behavior
- parsing and file IO semantics
- CLI option semantics and output formats
- metadata exposed to wrappers and tests

The CLI, the Python, R and JavaScript packages, and the Docker images all use this
core. They must not define runtime behavior of their own.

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

Everything in `src/` is in the namespace `infomap`. The folders are not namespaces. A
part with one way in has its own (`flow`, `input`), and so do helper functions with names
that say little alone (`text`, `infomath`, `columns`). `detail` is for what a header needs
but does not offer. What only one `.cpp` file uses is in an unnamed namespace. There is no
`using namespace` in `src/`.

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
The data and the objective of the columnar engine are in `src/core/columnar` and
`src/objective/columnar`. Those of the tree engine, and what both use, are in
`src/core` and `src/objective` themselves.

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

Public:

- the command line program, `Infomap`
- the Python package, `infomap`
- the R package, `infomap`
- the JavaScript package, `@mapequation/infomap`, with its React hook
  (`@mapequation/infomap/react`)
- the Python documentation site
- the Docker images for the command line (`docker/infomap.Dockerfile`) and for the
  notebooks (`docker/notebook.Dockerfile`)

The Docker images for building and testing the Python package
(`docker/python.Dockerfile`) and for Ubuntu (`docker/ubuntu.Dockerfile`) are internal.
We keep them building, but a release does not depend on them.

## Sources

| Path                        | What it owns                                                     |
| --------------------------- | ---------------------------------------------------------------- |
| `src/`                      | runtime behavior, options, output formats and the C++ API        |
| `interfaces/swig/`          | the functions of the core that the Python and R packages use. The files include no header in `src/` |
| `interfaces/parameters/overrides.json` | names, defaults and deprecations of the options in Python, R and JavaScript, where they differ from the command line |
| `interfaces/python/src/`    | the Python package                                               |
| `interfaces/python/source/` | the Python documentation site                                    |
| `interfaces/R/infomap/`     | the R package, with its README                                   |
| `interfaces/js/`            | the JavaScript package, with its README on npm                   |
| `interfaces/graphology/`    | the npm package for graphology graphs, with its README           |
| `test/fixtures/`            | input and expected output that the tests share                   |
| `README.rst`                | the front page of the repository and of the package on PyPI      |
| `BUILD.md`                  | how to build and test                                            |
| `RELEASING.md`              | how to release, and the policies for deprecation and versions    |
| `AGENTS.md`                 | rules for making a change, and what to run to verify it          |
| `CONTRIBUTING.md`           | which pull requests we accept                                    |

When two documents disagree, correct the one that owns the fact.

## Generated files

These files are in the repository, but are made from others. Do not edit them by hand.
Change the source, run the first command, and check with the second.

| Files                                                                     | Made from                                                 | Commands |
| ------------------------------------------------------------------------- | --------------------------------------------------------- | -------- |
| `interfaces/python/generated/`, `interfaces/python/src/infomap/_swig.py`  | `interfaces/swig/`                                        | `make build-python-swig`, `make test-python-swig-freshness` |
| `interfaces/R/generated/`                                                 | `interfaces/swig/`                                        | `make build-r-swig`, `make test-r-swig-freshness` |
| `interfaces/js/generated/`                                                | `src/config/ParameterCatalog.cpp` and `interfaces/parameters/overrides.json` | `make build-js-metadata`, `make test-js-metadata` |
| `_options.py` and the marked block in `_facade.py` in the Python package, the option files of the R and JavaScript packages, `interfaces/parameters/policy.md` | `src/config/ParameterCatalog.cpp` and `interfaces/parameters/overrides.json`, by `scripts/generate_binding_options.py` | `make build-binding-options`, `make test-binding-options-freshness` |
| `interfaces/R/infomap/man/` and `NAMESPACE`                               | the roxygen comments in `interfaces/R/infomap/R/`         | `make build-r-man`, `make test-r-man-freshness` |

`make build-docs` writes the Python documentation site to `docs/`, which is not in the
repository. [RELEASING.md](RELEASING.md#documentation-publishing) says how it is published.

## Build ownership

`make` is the way in for every build, test and package. Behind it, `cmake` builds the C++
tests and the builds with instrumentation, `swig` makes the wrappers for Python and R, and
`em++` and `rollup` make the JavaScript package.

`scripts/build_config.py` decides the compile and link flags of the native builds. Change a
flag there, and not in each build.
