# Infomap C++ examples

Small programs that use Infomap as a library.

| Program | Shows |
| ------- | ----- |
| [`example.cpp`](minimal/example.cpp) | a network added link by link, and the module and flow of each node |
| [`file-example.cpp`](minimal/file-example.cpp) | a network from a file, modules on several levels, and a `.tree` file |
| [`mem-example.cpp`](minimal/mem-example.cpp) | a network with state nodes |
| [`multi-example.cpp`](minimal/multi-example.cpp) | a multilayer network |
| [`meta-example.cpp`](minimal/meta-example.cpp) | categories on the nodes (metadata) |

## Build and run

From the repository root:

```bash
make test-cpp-examples
```

This builds the static library `lib/libInfomap.a`, copies the headers to
`include/`, and then compiles and runs each program in `examples/cpp/minimal/`.
Run a program from that folder to see its output:

```bash
cd examples/cpp/minimal
./example
```

## Your own program

Run `make build-lib` and compile against `include/` and `lib/libInfomap.a` as
C++14 or later:

```bash
c++ -std=c++14 -I<infomap>/include program.cpp <infomap>/lib/libInfomap.a <link flags> -o program
```

The library is built with OpenMP by default and your program has to link to it
too. `make doctor` prints the flags for your machine as `NATIVE_LDFLAGS`. Build
with `make build-lib OPENMP=0` to do without.

If you build the library with `FEATURES=...`, compile your program with the same
feature macros. They change the classes in the headers. `scripts/build_config.py`
lists them.

## What to know about the API

- `infomap::InfomapWrapper` in `Infomap.h` takes the same flags as the command
  line program. Add `--silent` to turn off the log on standard output.
- Build the network with the functions of `network()`. The network holds only
  what you add to it. The flow belongs to the run.
- Read the result with `iterLeafNodes()`, `iterModules()` or `iterTree()`. The
  iterator gives the place in the tree (`moduleId()`, `path()`, `depth()`), and
  the node it points to gives the ids and the flow (`physicalId`, `stateId`,
  `layerId`, `data.flow`). The node is valid until the next step.
- `moduleId()` starts from 1, as in the output files. It is the top module. Use
  `iterLeafNodes(2)` for the modules on the second level, and `iterLeafNodes(-1)`
  for the finest ones.
- `getLinks(true)` gives the flow on the links. After you add or remove a link or
  a node the flow is zero on all of them until the next run.
- Errors are exceptions derived from `std::exception`, also when the memory runs
  out. An `infomap::InfomapError` has a `code()`, which is the exit code of the
  command line program.
