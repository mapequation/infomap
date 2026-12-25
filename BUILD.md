# Building

This file covers the local build and verification paths that maintainers use
most often. Release policy lives in [RELEASING.md](RELEASING.md). Ownership
and source-of-truth rules live in [ARCHITECTURE.md](ARCHITECTURE.md).

## General notes

- Use `make help` to see the maintained target surface.
- Use `make doctor` to inspect tool availability and active build flags.
- `MODE=release|debug` is the source of truth for Infomap optimization and
  debug-symbol flags across the native CLI, Python extension, and CMake-based
  native tests.
- `OPENMP=0|1` controls whether the shared build policy adds OpenMP flags.
- Builds use all detected logical cores by default; add `JOBS=1` when you want
  a serial build.
- The repository uses
  [Conventional Commits](https://www.conventionalcommits.org).

Examples:

- `fix: correct output formatting`
- `fix(python): restore iterator behavior`
- `docs: refresh build instructions`

## Native CLI

Build policy summary:

- `MODE=release` adds the maintained release optimization flags.
- `MODE=debug` adds the maintained debug flags (`-O0 -g` on Clang/GCC-style
  toolchains).
- `make doctor` prints the resolved compile and link flags for the current
  settings.

Build the C++ binary from the repository root:

```bash
make build-native
```

On macOS with Homebrew `libomp`, use:

```bash
PATH="/opt/homebrew/bin:$PATH" \
CXXFLAGS="-I/opt/homebrew/opt/libomp/include" \
LDFLAGS="-L/opt/homebrew/opt/libomp/lib" \
make build-native
```

The build writes the compiled binary to `./Infomap`.

## C++ development

For editor and agent workflows, configure a clangd-friendly CMake build:

```bash
make configure-cpp-dev
```

This writes CMake output under `build/cmake-dev/` and links
`compile_commands.json` in the repository root. The default dev configuration
uses `INFOMAP_MODE=debug` and disables OpenMP for simpler local setup. Use
`CMAKE_DEV_OPENMP=1` when you need OpenMP in the dev build.

Run the fast C++ feedback path with:

```bash
make dev-cpp-check
```

Format C++ sources, or verify formatting; the check target does not rewrite
files:

```bash
make format-native
make format-native-check
```

Run the opt-in clang-tidy profile with:

```bash
make tidy-native
```

On macOS with Homebrew LLVM, use the matching compiler if `clang-tidy` cannot
resolve the standard library from the default AppleClang compile database:

```bash
make tidy-native CMAKE_DEV_CXX_COMPILER=/opt/homebrew/opt/llvm/bin/clang++
```

The same dev build is available through CMake Presets:

```bash
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

Use `dev-openmp` instead of `dev` for an OpenMP-enabled preset.

### Feature flags

Native C++ builds and Python wheel builds support experimental compile-time
feature flags. They are off by default. R and JavaScript builds do not expose
a feature-flag surface.

To configure a feature-enabled CMake build, pass feature names through
`INFOMAP_FEATURES`:

```bash
cmake -S . -B build/cmake-feature-x -DINFOMAP_FEATURES=feature-x
cmake --build build/cmake-feature-x --target infomap_cli
```

To configure a feature-enabled Make native build, pass feature names through
`FEATURES`:

```bash
make build-native FEATURES=feature-x
```

Configure a feature-enabled Python wheel or editable local install through the
same `FEATURES` variable:

```bash
FEATURES=regularized-multilayer make build-python
FEATURES=regularized-multilayer make dev-python-install
```

`scripts/build_config.py` defines the feature names. Enable the existing SIMD
log optimization with the feature `simd-log`:

```bash
make build-native NATIVE_ARCH=1 FEATURES=simd-log
cmake -S . -B build/cmake-simd -DINFOMAP_NATIVE_ARCH=ON -DINFOMAP_FEATURES=simd-log
```

For the maintained CMake-based native test target, pass feature names through
`TEST_CMAKE_ARGS`:

```bash
make test-native TEST_CMAKE_ARGS='-DINFOMAP_FEATURES=feature-x'
```

To add a new feature flag:

1. Register it in `scripts/build_config.py`.
2. Gate the related `Config` fields, `parameterCatalog()` entries, and
   implementation with the macro named by the feature registry's `define` field.
3. Cover both the default-off and enabled builds in tests.

Feature flags are compile-time build inputs, not runtime API options.
`--version` and Python `infomap.build_info()` report enabled features from
build-config metadata. `scripts/build_config.py` is the source of truth for
feature names, compile definitions, dependencies, and conflicts.

## Python package

`make build-python` uses the same shared `MODE`/`OPENMP` policy as
`make build-native`. Native and Python builds stay aligned unless you pass
extra flags explicitly with `CPPFLAGS`, `CXXFLAGS`, or `LDFLAGS`.

Building the Python package requires Python packaging tooling. The normal
build uses the tracked SWIG artifacts committed under `interfaces/python/`;
you need SWIG 4.5.1 only when you refresh those tracked wrapper outputs.
Docs builds and doctest verification need Sphinx.

On macOS with Homebrew:

```bash
brew install sphinx-doc libomp
# Optional, only if regenerating SWIG outputs:
brew install swig
```

Install development dependencies, build the extension, then run the full Python
verification path:

```bash
python -m pip install -e '.[test,docs,examples,release]'

PATH="/opt/homebrew/bin:$PATH" \
CXXFLAGS="-I/opt/homebrew/opt/libomp/include" \
LDFLAGS="-L/opt/homebrew/opt/libomp/lib" \
make build-python

make dev-python-install
make test-python
```

Run `make dev-python-install` again after you change C++ extension sources,
SWIG interfaces, or tracked SWIG outputs. Local tests import the installed
editable package; if you do not reinstall, they can load an older `_infomap`
extension that does not match the current Python wrapper.

More targeted checks are available when you only need one slice:

- `make test-python-unit`
- `make test-python-doctest`
- `make test-python-examples`

CI uses two Python coverage tiers. Pull requests run the quick tier: Python
3.14 on Ubuntu with unit tests, plus a Windows smoke test. The full tier keeps
the broader Python version matrix, doctests, examples, and release smoke checks
for `master`, release, prerelease, and manual workflow runs. Release and
prerelease workflows still build the Python sdist and platform wheels.

The extension builds against the limited API of the lowest supported Python,
the floor in `requires-python`, so it is an abi3 extension: one wheel per
platform serves every supported Python version. The file is named
`_infomap.abi3.so` (`_infomap.pyd` on Windows) whichever Python builds it,
because that is the name all of them import. An interpreter prefers an
extension tagged for its own version, so the build removes such a
version-tagged `_infomap` beside the abi3 one it produces. Free-threaded
CPython cannot load abi3 extensions and gets an extension built for its own
version.

To build the Python extension in debug mode, pass the same mode override:

```bash
make build-python MODE=debug
```

Build source and wheel distributions locally when needed:

```bash
make release-python-dist
```

## R package

`make build-r` builds an R source tarball of the `infomap` R package
under `interfaces/R/infomap/`. The package wraps the same C++ core via
SWIG-generated R bindings tracked in `interfaces/R/generated/`.

Building the R package requires R, Python 3 (for the staging script),
and a C++ toolchain. You need SWIG 4.5.1 only when you refresh the
tracked SWIG outputs.

On macOS with Homebrew:

```bash
brew install r libomp
# Optional, only if regenerating SWIG outputs:
brew install swig
```

Local maintainer flow:

```bash
make build-r-stage          # stage skeleton + C++ core into build/R/infomap
make dev-r-install          # R CMD INSTALL into the user library
make test-r                 # R CMD check --as-cran on the staged package
make test-r-examples        # run examples/R/*.R against the installed package
```

Build a tarball and platform binary:

```bash
make build-r                # writes dist/R/infomap_X.Y.Z.tar.gz
make build-r-binary         # writes dist/R/infomap_X.Y.Z.tgz (or .zip on Windows)
```

Refresh tracked SWIG outputs (only when the SWIG interface changes):

```bash
make build-r-swig
make test-r-swig-freshness
```

Regenerate the package's roxygen-managed Rd and NAMESPACE after
changing `R/Infomap.R`:

```bash
R CMD INSTALL --with-keep.source build/R/infomap
Rscript -e 'roxygen2::roxygenise("interfaces/R/infomap")'
```

The core sources are C++14 (`CXX_STANDARD` in `scripts/build_config.py`),
because igraph vendors `src/` and compiles it as C++14.

The R skeleton declares C++17 (`SystemRequirements: C++17`,
`CXX_STD = CXX17`). This lets R's build system provide the standard flag
portably on r-universe, and it keeps non-portable `-std=...` flags out of
`PKG_CXXFLAGS`.

On macOS, `mk/r.mk` writes a temporary Makevars that pins
`CC=/usr/bin/clang` and `CXX=/usr/bin/clang++` so the compiled `.so` is
ABI-compatible with Homebrew R's libc++. `mk/r.mk` documents this
workaround and tags it for removal once Homebrew R links against LLVM
libc++.

## JavaScript worker package

The JavaScript package requires
[Emscripten](https://emscripten.org/docs/getting_started/downloads.html) and
Node.js.

Typical local flow:

```bash
git clone https://github.com/emscripten-core/emsdk.git
cd emsdk
./emsdk install 5.0.5
./emsdk activate 5.0.5
source ./emsdk_env.sh
cd /path/to/infomap
npm ci
make build-js-metadata
make build-js
make test-js-metadata
make test-js
```

Keep local maintainer builds on the same emsdk version that CI uses: `5.0.5`.

What each target does:

- `make build-js-metadata` refreshes the tracked metadata under
  `interfaces/js/generated/`
- `make build-js` builds the worker and stages the public npm package in
  `dist/npm/package/`
- `make test-js-metadata` verifies that the tracked metadata is fresh
- `make test-js` packs the npm package and smoke-tests the packaged example

`interfaces/js/README.md` is the source README for the public npm package.
The main package exports `@mapequation/infomap/react`.

## Documentation

Building the Python package requires Python packaging tooling and Sphinx.
Only SWIG maintainer tasks such as regenerating tracked wrapper outputs require
SWIG itself.

The Python docs source lives under `interfaces/python/source/`.
`README.rst` provides the landing-page content reused in the generated docs.

On macOS with Homebrew:

```bash
brew install sphinx-doc libomp
```

`make build-python` builds a wheel from the repo root using the tracked SWIG
artifacts under `interfaces/python/generated/` and
`interfaces/python/src/infomap/_swig.py`. If you need to refresh those
tracked files, use SWIG 4.5.1 and run:

```bash
make build-python-swig
make test-python-swig-freshness
```

The current automated macOS wheel build in CI/release uses
`MACOSX_DEPLOYMENT_TARGET=15.0`. If you need broader compatibility than the
published wheel currently provides, verify that policy before you change the
release pipeline.

## Native tests and benchmarks

`make test-native` and `make bench-native` pass `MODE` through to the shared
build policy used by CMake. `CMAKE_BUILD_TYPE` is still forwarded for generator
and output-directory behavior, but it does not override Infomap's own
optimization/debug policy.

Examples:

```bash
make test-native
make test-native MODE=debug
make bench-native MODE=debug CMAKE_BUILD_TYPE=Debug
```

### Fuzzing

`make fuzz` builds and runs a libFuzzer harness over the network intake
(`buildNetworkFromInput`, which routes JSON vs Pajek-style input), compiled with
libFuzzer + ASan/UBSan. It is **Clang-only** and opt-in
(`-DINFOMAP_BUILD_FUZZERS=ON`); the default build and `ctest` exclude the
harness. Fixtures under `test/fixtures/networks` and `examples/networks`
seed the corpus.

```bash
make fuzz                 # ~60s smoke run (needs a Clang with libFuzzer)
make fuzz FUZZ_SECONDS=300
make fuzz FUZZ_CXX=/opt/homebrew/opt/llvm/bin/clang++ FUZZ_CC=/opt/homebrew/opt/llvm/bin/clang
```

`make fuzz FUZZ_TARGET=run` builds and runs a second harness,
`test/fuzz/fuzz_run.cpp`. Its first 8 input bytes choose the options (flow
model, recorded teleportation, Markov time, two-level, module preference,
entropy correction, regularization, multilayer relaxation, bipartite
teleportation, meta data), the rest is a network. It runs one trial with a
small budget, and the fuzz build checks the flow invariants after each phase.
A broken invariant aborts, like a crash. Its seeds are the same fixtures
behind a few option headers, and its corpus is `build/fuzz/corpus-run`. Pass
extra libFuzzer flags with `FUZZ_ARGS`, e.g. `FUZZ_ARGS="-fork=3
-ignore_crashes=1"` to keep going after a finding. Open bugs it would hit on
every run are listed in `isKnownFinding()` and pinned as `should_fail` cases in
`test/cpp/test_map_equation_invariants.cpp`.

`make fuzz FUZZ_TARGET=cluster` builds and runs a third harness,
`test/fuzz/fuzz_cluster.cpp`, for cluster data (`--cluster-data`). Its first 3
input bytes choose one of a few small fixed networks, the file format (`.clu`,
`.tree` or `.ftree`) and the options (hard or soft partition, `--no-infomap`,
two-level, directed, a few objectives); the rest is the cluster file. Besides
the flow invariants it checks that the reported codelength is the codelength
of the finished tree, also when that tree is read back by a fresh run with
`--no-infomap`, that `--no-infomap` keeps the partition it was given, and that
a hard partition is not split. Its seeds are the cluster fixtures and
Infomap's own output for the fixed networks (`test/fuzz/cluster_seeds/`), and
its corpus is `build/fuzz/corpus-cluster`. Its open bugs are listed in its own
`isKnownFinding()` and pinned as `should_fail` cases in
`test/cpp/test_partition.cpp`.

A nightly non-blocking `.github/workflows/fuzz.yml` runs all three targets on
Linux for 30 minutes each, and `.github/workflows/fuzz-pr.yml` runs each target for 60 s on PRs
that touch the code it covers, also non-blocking. The fuzzer writes findings under `build/fuzz/` as `crash-*` /
`timeout-*` / `leak-*` (`run-crash-*` and `cluster-crash-*` and so on for the
other targets); reproduce one with:

```bash
build/fuzz/fuzz_intake build/fuzz/crash-<hash>
build/fuzz/fuzz_run build/fuzz/run-crash-<hash>
build/fuzz/fuzz_cluster build/fuzz/cluster-crash-<hash>
```

`fuzz_run` prints the options and any meta data of a finding, so the network
(the input after its first 8 bytes) replays in a debug build of the CLI.
`fuzz_cluster` prints the network, the options and the cluster file.

macOS note: Apple Clang lacks libFuzzer (use Homebrew LLVM via `FUZZ_CXX`).
A Homebrew-LLVM fuzzer binary can fail to *run* on macOS due to a libc++ ABI
mismatch even though it builds. If it does, run the fuzzer on Linux.

### Coverage

`make coverage` builds a one-off coverage map of `src/` with Clang
source-based coverage (`-DINFOMAP_ENABLE_COVERAGE=ON`, `llvm-profdata`,
`llvm-cov`). It runs the C++ tests and CLI checks (ctest), then each fuzz target
for `COVERAGE_FUZZ_SECONDS` (default 60, `0` skips them), and with
`COVERAGE_PYTHON=1` the Python tests against an instrumented extension. It
writes `build/coverage/report/index.html` and a per-file line and branch
summary in `build/coverage/summary.txt`. It is not a gate: failing tests do not
stop the report. `llvm-cov` warns about functions with mismatched data; those
are header functions that the Python extension compiles with other defines.
`COVERAGE_OPENMP=1` (with `COVERAGE_FUZZ_SECONDS=0`) covers the OpenMP paths.

A weekly non-blocking `.github/workflows/coverage.yml` runs it with
`COVERAGE_PYTHON=1`, uploads the report as the `coverage-report` artifact, lists
the files with the most lines not run in the job summary, and fails when the
share of lines run falls below `LINE_FLOOR` in that file.

```bash
make coverage COVERAGE_CXX=/opt/homebrew/opt/llvm/bin/clang++ COVERAGE_CC=/opt/homebrew/opt/llvm/bin/clang
make coverage COVERAGE_FUZZ_SECONDS=0     # Apple Clang: no libFuzzer
make coverage COVERAGE_PYTHON=1           # needs setuptools and the test extras
```

Build source and wheel distributions locally when needed:

```bash
make release-python-dist
```

After the normal Python setup from the section above, build the Sphinx
site with:

```bash
make build-docs
```

The build writes the output to `docs/` as untracked build artefacts; do not
commit them. CI runs `make build-docs` on PRs that touch docs-relevant
files (see the `docs` job in `.github/workflows/ci.yml`), and the release
workflow builds and deploys the site to GitHub Pages.

## Docker

Docker is supported, but it is a smaller maintainer surface than the native,
Python, and JavaScript build paths.

Supported images:

- CLI image: `docker/infomap.Dockerfile`
- Notebook image: `docker/notebook.Dockerfile`

Internal-supported images:

- Python build/test image: `docker/python.Dockerfile`
- Ubuntu compatibility image: `docker/ubuntu.Dockerfile`

Use Docker Compose v2 commands with the local compose file, for example:

```bash
docker compose run --rm infomap
```
