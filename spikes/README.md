# Binding prototypes

Prototypes behind the proposals to replace the SWIG bindings: nanobind for
Python ([#1533](https://github.com/mapequation/infomap/issues/1533)) and cpp11
for R ([#1534](https://github.com/mapequation/infomap/issues/1534)). No build
or test target of the repository touches this directory. The code shows that
each swap is possible and what it costs, and it is the starting point for the
first pull request of each issue.

Both prototypes are written for and measured against `0c0d5e5` (2.16.1, SWIG
4.4.1) on Linux x86-64 with GCC 13. Windows, macOS and aarch64 are untried.

## nanobind/

A nanobind 3.1.0 binding of everything `infomap._core.Core` reaches, plus the
public `InfoNode` and the five iterator types.

- `infomap_nb.cpp` is the binding.
- `numpy_links.inc` and `log_sink.inc` are the NumPy readers and
  `PythonLogSink`, copied unchanged from `interfaces/swig/Infomap.i` at
  `0c0d5e5`.
- `_bindings.py` takes the place of
  `interfaces/python/src/infomap/_bindings.py`. It loads the nanobind module
  unless the environment variable `INFOMAP_BINDING` is `swig`.

Build and test from the repository root:

```bash
python -m pip install nanobind==3.1.0
cmake -S spikes/nanobind -B build/nb -G Ninja \
  -DPython_EXECUTABLE="$(command -v python)" \
  -Dnanobind_DIR="$(python -m nanobind --cmake_dir)"
cmake --build build/nb
cp build/nb/_infomap_nb.*.so interfaces/python/src/infomap/
cp spikes/nanobind/_bindings.py interfaces/python/src/infomap/_bindings.py
PYTHONPATH=interfaces/python/src python -m pytest test/python
```

`-DINFOMAP_NB_SPLIT=ON` builds one abi3 binary for Python 3.11 and later,
which needs the PyPI package `nanobind-backend` at run time.
`-DINFOMAP_NB_STABLE_ABI=ON` selects nanobind's own stable ABI, which starts
at Python 3.12. CMake is a convenience here: the module also builds with plain
compiler calls from the sources in the nanobind pip package.

On `4e3c3d1` with Python 3.11, 3,696 tests pass and 2 fail:

- `test_api.py::test_from_options_uses_package_construct_args` replaces
  `__init__` on SWIG's Python class, which a compiled type does not allow.
- `test_build_config.py::test_the_installed_extension_is_abi3` looks for the
  abi3 SWIG extension, which this build does not produce.

## cpp11/

A cpp11 binding of the engine surface that the R package uses.

- `bindings.cpp` goes in the package's `src/`.
- `backend.R` goes in `R/`. It is a thin shim with the method names of the
  SWIG object, so that the R6 class runs unchanged. A real swap calls the
  `im_*` functions from the R6 class directly and needs no shim.

To try it, stage and install the package once with `make dev-r-install` and
copy `build/R/infomap`, which keeps the compiled engine objects. In the copy:

1. Remove `src/infomap_wrap.cpp`, `R/swig_bindings.R`,
   `R/swig_delete_aliases.R`, `configure` and `cleanup`.
2. Add `bindings.cpp` and `backend.R`.
3. Add `LinkingTo: cpp11` to `DESCRIPTION` and change `useDynLib(infomap)` in
   `NAMESPACE` to `useDynLib(infomap, .registration = TRUE)`.
4. Run `cpp11::cpp_register()` and install the copy.

With R 4.3.3, cpp11 0.4.7 and testthat 3.2.1 at `0c0d5e5`, 149 of 155 tests
pass. Five failures are tests in `test-bulk-results.R` that walk the SWIG
iterator node by node, which the R6 class never does and the prototype does not
bind. The sixth, in `test-modules.R`, fails on the SWIG binding as well with
that testthat version. The prototype is not rebuilt on a later commit;
`interfaces/R/infomap` is the same at `0c0d5e5` and `4e3c3d1`.

## bench/

The scripts behind the numbers in the two issues.

- `bench_core.py <module> [label]` times single calls on any module that
  exposes `InfomapWrapper`, for example `infomap._swig` or
  `infomap._infomap_nb`.
- `bench_facade.py <label>` times the public Python API end to end.
- `bench_r.R` and `bench_r2.R` do the same for the installed R package.
- `run_r_tests.R <tests directory>` runs the testthat suite against the
  installed R package and prints the counts.
