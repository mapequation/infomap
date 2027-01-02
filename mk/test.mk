##@ Checks, tests and benchmarks

CMAKE_TEST_BUILD_DIR ?= build/cmake
CMAKE_DEV_BUILD_DIR ?= build/cmake-dev
CMAKE_DEV_GENERATOR ?= Ninja
CMAKE_DEV_OPENMP ?= 0
CMAKE_DEV_CXX_COMPILER ?=
CMAKE_DEV_OSX_SYSROOT ?= $(if $(filter Darwin,$(UNAME_S)),$(shell xcrun --show-sdk-path 2>/dev/null || true),)
CLANG_TIDY_WARNINGS_AS_ERRORS ?=
SANITIZER_BUILD_DIR ?= build/cmake-sanitizers
DEFAULT_CMAKE_BUILD_TYPE := $(if $(filter debug,$(MODE)),Debug,RelWithDebInfo)
CMAKE_BUILD_TYPE ?= $(DEFAULT_CMAKE_BUILD_TYPE)
CMAKE_TEST_TARGET ?= infomap_cpp_tests
CMAKE_GENERATOR ?=
CMAKE_CXX_COMPILER ?=
TEST_CMAKE_ARGS ?=
CTEST_ARGS ?=
SANITIZER_CXX ?= clang++
SANITIZER_CMAKE_ARGS ?=
TSAN_BUILD_DIR ?= build/cmake-tsan
TSAN_CXX ?= clang++
TSAN_CMAKE_ARGS ?=
TSAN_OMP_NUM_THREADS ?= 4
TSAN_SUPPRESSIONS ?= $(CURDIR)/test/tsan.supp
# Archer (libarcher, from LLVM's openmp/tools/archer) tells TSan about OpenMP's
# own synchronisation. Without it every barrier, reduction and task wait reads
# as a race. Linux LLVM packages ship it in the LLVM lib dir, two levels above
# clang's resource dir; Homebrew does not ship it, see test-tsan below.
TSAN_ARCHER_LIB ?= $(shell p=$$($(TSAN_CXX) -print-resource-dir 2>/dev/null)/../../libarcher.so; [ -f "$$p" ] && echo "$$p")
PYTHON_ASAN_CXX ?= clang++
PYTHON_ASAN_BUILD_DIR ?= build/python-asan
PYTHON_ASAN_PYTEST_ARGS ?= test/python
PYTHON_THREADS_NUM_THREADS ?= 4
PYTHON_THREADS_TESTS ?= $(addprefix $(PYTHON_TEST_DIR)/,test_reference_codelength.py \
	test_reference_flow.py test_exhaustive_optimum.py test_metamorphic.py \
	test_pairwise_options.py test_thread_comparison.py \
	test_network_properties.py)
R_SANITIZER_CXX ?= clang++
FUZZ_BUILD_DIR ?= build/fuzz
FUZZ_SECONDS ?= 60
FUZZ_CXX ?= clang++
FUZZ_CC ?= clang
FUZZ_SEED_DIRS ?= test/fixtures/networks test/fixtures/networks/json examples/networks
# intake (the parsers), run (a full run with fuzzer-chosen options) or cluster
# (cluster data input on small fixed networks).
FUZZ_TARGET ?= intake
FUZZ_ARGS ?=
FUZZ_CORPUS_DIR ?= $(FUZZ_BUILD_DIR)/corpus$(if $(filter-out intake,$(FUZZ_TARGET)),-$(FUZZ_TARGET))
FUZZ_ARTIFACT_PREFIX ?= $(FUZZ_BUILD_DIR)/$(if $(filter-out intake,$(FUZZ_TARGET)),$(FUZZ_TARGET)-)
FUZZ_MAX_LEN ?= $(FUZZ_MAX_LEN_$(FUZZ_TARGET))
# What make fuzz and make coverage share about each target: the longest input, the
# options, the seeds, and how to write the seeds that are not files in the repository.
# The last two are given the directory that the seeds are written to.
FUZZ_MAX_LEN_intake := 1048576
FUZZ_MAX_LEN_run := 8192
FUZZ_MAX_LEN_cluster := 4096
fuzz_options = -timeout=10 -dict=test/fuzz/$(if $(filter cluster,$(1)),cluster,intake).dict
fuzz_seeds = $(if $(filter intake,$(1)),$(FUZZ_SEED_DIRS),$(2)/seeds-$(1))
write_seeds_run = sh test/fuzz/seed_run_corpus.sh $(1)/seeds-run $(foreach dir,$(FUZZ_SEED_DIRS),$(wildcard $(dir)/*.net $(dir)/*.json))
write_seeds_cluster = sh test/fuzz/seed_cluster_corpus.sh $(1)/seeds-cluster test/fuzz/cluster_seeds/* $(wildcard test/fixtures/clusters/*)
COVERAGE_BUILD_DIR ?= build/coverage
COVERAGE_CXX ?= clang++
COVERAGE_CC ?= clang
# The profile tools have to match the compiler's LLVM version, so ask it.
LLVM_PROFDATA ?= $(shell $(COVERAGE_CXX) -print-prog-name=llvm-profdata 2>/dev/null)
LLVM_COV ?= $(shell $(COVERAGE_CXX) -print-prog-name=llvm-cov 2>/dev/null)
# Seconds of fuzzing per fuzz target; 0 skips them (they need libFuzzer).
COVERAGE_FUZZ_SECONDS ?= 60
COVERAGE_FUZZ_ARGS ?= -fork=2 -ignore_crashes=1 -ignore_timeouts=1 -ignore_ooms=1
# 1 also runs test/python against an instrumented extension. The active Python
# needs setuptools and the test extras.
COVERAGE_PYTHON ?= 0
# 1 builds with OpenMP, which the parallel trial and move paths need.
COVERAGE_OPENMP ?= 0
COVERAGE_FLAGS := -fprofile-instr-generate -fcoverage-mapping
BENCHMARK_OUTPUT ?= build/benchmarks/python-benchmarks.json
BENCHMARK_SUMMARY ?=
NATIVE_BENCHMARK_TARGET ?= infomap_native_benchmark
NATIVE_BENCHMARK_OUTPUT ?= build/benchmarks/native-benchmarks.json
NATIVE_BENCHMARK_SUMMARY ?=
NATIVE_BENCHMARK_PROFILE ?= baseline
NATIVE_BENCHMARK_REPEATS ?= 3
NATIVE_BENCHMARK_WARMUP_RUNS ?= 0
NATIVE_BENCHMARK_ITERATIONS ?= 1
NATIVE_BENCHMARK_FLAGS ?=
NATIVE_BENCHMARK_GENERATED_DIR ?=
# The correctness sweep over the benchmark networks (#1256) runs a debug build, which checks
# the flow invariants, from its own path so it does not replace ./Infomap.
BENCH_CORRECTNESS_BINARY ?= build/bench-correctness/Infomap
BENCH_CORRECTNESS_ARGS ?=

# Python tells its own path, since CMake on Windows cannot read the one that the shell has.
CMAKE_PYTHON = $(shell $(PYTHON_FOR_BUILD_CONFIG) -c "import sys; print(sys.executable.replace(chr(92), '/'))")

# Configure a CMake build: $(call cmake_configure,<build dir>,<generator>,<compiler>,<arguments>).
# An empty generator or compiler leaves the choice to CMake. The arguments come last, so
# they replace what is set here.
cmake_configure = "$(CMAKE)" -S . -B $(1) $(if $(2),-G $(2)) \
	$(if $(3),-DCMAKE_CXX_COMPILER=$(3)) \
	-DCMAKE_CXX_COMPILER_LAUNCHER=$(CCACHE_LAUNCHER) \
	-DINFOMAP_FEATURES="$(FEATURES)" \
	-DINFOMAP_EXTRA_CPPFLAGS="$(CPPFLAGS)" \
	-DINFOMAP_EXTRA_CXX_FLAGS="$(CXXFLAGS)" \
	-DINFOMAP_EXTRA_LINK_FLAGS="$(LDFLAGS)" \
	-DPython3_EXECUTABLE="$(CMAKE_PYTHON)" \
	$(4)
cmake_bool = $(if $(filter 1,$(1)),ON,OFF)

# The build that MODE, OPENMP and NATIVE_ARCH describe, for the tests and the benchmark.
define configure_native_cmake
	@$(call cmake_configure,$(CMAKE_TEST_BUILD_DIR),$(CMAKE_GENERATOR),$(CMAKE_CXX_COMPILER), \
		-DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) \
		-DINFOMAP_MODE=$(MODE) \
		-DINFOMAP_USE_OPENMP=$(call cmake_bool,$(OPENMP)) \
		-DINFOMAP_NATIVE_ARCH=$(call cmake_bool,$(NATIVE_ARCH)) \
		$(TEST_CMAKE_ARGS))
endef

define warn_cmake_build_type_mismatch
	@if [ "$(MODE)" = "debug" ] && [ "$(CMAKE_BUILD_TYPE)" != "Debug" ]; then \
		printf "%s\n" "Warning: MODE=debug controls Infomap compile flags; CMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) only affects generator metadata and output layout."; \
	fi
	@if [ "$(MODE)" = "release" ] && [ "$(CMAKE_BUILD_TYPE)" = "Debug" ]; then \
		printf "%s\n" "Warning: MODE=release controls Infomap compile flags; CMAKE_BUILD_TYPE=Debug only affects generator metadata and output layout."; \
	fi
endef

.PHONY: check configure-cpp-dev tidy-native test-cpp-strict-warnings dev-cpp-check test-cpp-stream-policy test-native test-binding-options-freshness test-fast test-sanitizers test-tsan test-python-asan test-python-threads test-python-slow test-r-asan test-r-valgrind fuzz coverage bench-python bench-native bench-correctness

configure-cpp-dev: ## Configure a clangd-friendly CMake dev build.
	@$(call cmake_configure,$(CMAKE_DEV_BUILD_DIR),$(CMAKE_DEV_GENERATOR),$(CMAKE_DEV_CXX_COMPILER), \
		$(if $(CMAKE_DEV_OSX_SYSROOT),-DCMAKE_OSX_SYSROOT=$(CMAKE_DEV_OSX_SYSROOT)) \
		-DCMAKE_BUILD_TYPE=Debug \
		-DINFOMAP_MODE=debug \
		-DINFOMAP_USE_OPENMP=$(call cmake_bool,$(CMAKE_DEV_OPENMP)) \
		-DINFOMAP_NATIVE_ARCH=$(call cmake_bool,$(NATIVE_ARCH)) \
		-DCMAKE_EXPORT_COMPILE_COMMANDS=ON)
	@ln -sfn $(CMAKE_DEV_BUILD_DIR)/compile_commands.json compile_commands.json

# Clang only: GCC names and scopes several of the warnings differently.
STRICT_WARNINGS_CXX ?= clang++

# clang-tidy takes the files it is given one at a time, so each gets a process of
# its own, $(JOBS) at once. xargs fails if any of them does, after all have run.
tidy-native: configure-cpp-dev ## Run clang-tidy over C++ source files.
	@printf '%s\n' $(SOURCES) | xargs -n 1 -P $(JOBS) $(CLANG_TIDY) --quiet $(if $(CLANG_TIDY_WARNINGS_AS_ERRORS),--warnings-as-errors='$(CLANG_TIDY_WARNINGS_AS_ERRORS)',) -p $(CMAKE_DEV_BUILD_DIR)

test-cpp-strict-warnings: ## Fail on strict compiler warnings in the C++ sources.
	@$(PYTHON) scripts/check_strict_warnings.py --cxx "$(STRICT_WARNINGS_CXX)"

dev-cpp-check: format-native-check test-cpp-stream-policy ## Run the fast C++ developer feedback suite.
	@$(MAKE) test-native MODE=debug OPENMP=0 CMAKE_GENERATOR="$(CMAKE_DEV_GENERATOR)" CMAKE_TEST_BUILD_DIR=$(CMAKE_DEV_BUILD_DIR) CMAKE_BUILD_TYPE=Debug

test-cpp-stream-policy: ## Verify runtime C++ does not use direct global std streams outside approved files.
	@$(PYTHON) scripts/check_cpp_stream_policy.py

# The repo rules and lint gates CI runs, on this branch's changes, without a
# build: what to run before a push. Needs no git hooks. Covers uncommitted and
# untracked files too, so it works before the first commit as well.
CHECK_BASE ?= origin/master

check: ## Run the repo rules and lint gates on this branch's changes, no build.
	@$(PYTHON) scripts/check_agent_rules.py $(CHECK_BASE)
	@$(PYTHON) scripts/check_reference_edits.py $(CHECK_BASE)
	@$(PYTHON) scripts/check_cpp_stream_policy.py >/dev/null
	@$(PYTHON) scripts/check_layers.py >/dev/null
	@if ! $(PRECOMMIT) --version >/dev/null 2>&1; then \
		printf "make check: pre-commit is not installed.\n    Fix: run 'make dev-bootstrap', or 'pip install pre-commit'.\n"; \
		exit 1; \
	fi; \
	base="$$(git merge-base $(CHECK_BASE) HEAD)"; \
	files="$$( { git diff --name-only --diff-filter=d "$$base"; git ls-files --others --exclude-standard; } | sort -u)"; \
	if [ -n "$$files" ]; then \
		SKIP="$${SKIP:-pyright-core}" $(PRECOMMIT) run --hook-stage pre-commit --files $$files; \
	fi

test-binding-options-freshness: build-native ## Verify tracked binding option APIs are current.
	@$(PYTHON_FOR_BUILD_CONFIG) $(BINDING_OPTIONS_SCRIPT) --check --infomap-bin ./Infomap --output-root .

test-native: ## Configure, build, and run the C++ doctest suite via CMake/CTest.
	$(warn_cmake_build_type_mismatch)
	$(configure_native_cmake)
	@"$(CMAKE)" --build $(CMAKE_TEST_BUILD_DIR) --target $(CMAKE_TEST_TARGET) --parallel $(JOBS)
	@"$(CTEST)" --test-dir $(CMAKE_TEST_BUILD_DIR) --output-on-failure $(CTEST_ARGS)

test-fast: test-cpp-stream-policy test-native test-python-unit ## Run the fast native + Python feedback suite.
	@true

test-sanitizers: ## Run the C++ test suite under ASan/UBSan.
	@$(call cmake_configure,$(SANITIZER_BUILD_DIR),$(CMAKE_GENERATOR),$(SANITIZER_CXX), \
		-DCMAKE_BUILD_TYPE=Debug \
		-DINFOMAP_MODE=debug \
		-DINFOMAP_USE_OPENMP=OFF \
		-DINFOMAP_ENABLE_SANITIZERS=ON \
		-DINFOMAP_FP_TRAPS=ON \
		$(SANITIZER_CMAKE_ARGS))
	@"$(CMAKE)" --build $(SANITIZER_BUILD_DIR) --target $(CMAKE_TEST_TARGET) --parallel $(JOBS)
	@ASAN_OPTS="strict_string_checks=1"; \
	if [ "$$(uname -s)" = "Darwin" ]; then \
		ASAN_OPTS="$$ASAN_OPTS:detect_leaks=0"; \
	else \
		ASAN_OPTS="$$ASAN_OPTS:detect_leaks=1"; \
	fi; \
	ASAN_OPTIONS="$$ASAN_OPTS" UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 "$(CTEST)" --test-dir $(SANITIZER_BUILD_DIR) --output-on-failure $(CTEST_ARGS)

# Run the C++ tests and the CLI's OpenMP paths (test/scripts/check_tsan_cli.py)
# under ThreadSanitizer with OpenMP on. Clang and LLVM's libomp only, with
# Archer loaded through OMP_TOOL_LIBRARIES. -O1 keeps TSan's slowdown bearable
# while the stacks stay readable. Suppressions for reports from the
# uninstrumented runtime live in test/tsan.supp.
#
# On Linux, install clang and the matching libomp-dev; Archer is found in the
# LLVM lib dir (pass LDFLAGS="-L<that dir>" if -lomp does not resolve). On
# macOS, Homebrew's llvm/libomp do not ship Archer. Build it from
# the one source file for your LLVM version and pass the path:
#   curl -fsSLO https://raw.githubusercontent.com/llvm/llvm-project/llvmorg-<version>/openmp/tools/archer/ompt-tsan.cpp
#   clang++ -std=c++17 -O2 -shared -fPIC -undefined dynamic_lookup \
#     -I$$(brew --prefix libomp)/include ompt-tsan.cpp -o libarcher.dylib
#   make test-tsan TSAN_ARCHER_LIB=$$PWD/libarcher.dylib
test-tsan: ## Run the C++ tests and threaded CLI runs under TSan with OpenMP.
	@if [ -z "$(TSAN_ARCHER_LIB)" ] || [ ! -f "$(TSAN_ARCHER_LIB)" ]; then \
		printf "%s\n" "test-tsan: Archer not found; set TSAN_ARCHER_LIB (see mk/test.mk)." >&2; \
		exit 1; \
	fi
	@$(call cmake_configure,$(TSAN_BUILD_DIR),$(CMAKE_GENERATOR),$(TSAN_CXX), \
		-DCMAKE_BUILD_TYPE=RelWithDebInfo \
		-DINFOMAP_MODE=release \
		-DINFOMAP_USE_OPENMP=ON \
		-DINFOMAP_ENABLE_TSAN=ON \
		-DINFOMAP_EXTRA_CXX_FLAGS="-O1 -g $(CXXFLAGS)" \
		$(TSAN_CMAKE_ARGS))
	@"$(CMAKE)" --build $(TSAN_BUILD_DIR) --target $(CMAKE_TEST_TARGET) --parallel $(JOBS)
	@OMP_TOOL_LIBRARIES="$(abspath $(TSAN_ARCHER_LIB))" OMP_NUM_THREADS=$(TSAN_OMP_NUM_THREADS) \
		TSAN_OPTIONS="ignore_noninstrumented_modules=1 abort_on_error=0 second_deadlock_stack=1 suppressions=$(TSAN_SUPPRESSIONS)" \
		"$(CTEST)" --test-dir $(TSAN_BUILD_DIR) --output-on-failure $(CTEST_ARGS)

# Run the Python tests against an extension built with ASan/UBSan (the flags of
# test-sanitizers, OpenMP off), with the sanitizer runtime preloaded into the
# interpreter. The build goes to PYTHON_ASAN_BUILD_DIR; the dev install is not
# touched. Narrow the run with PYTHON_ASAN_PYTEST_ARGS, e.g.
# PYTHON_ASAN_PYTEST_ARGS=test/python/test_binding_lifetimes.py.
#
# The interpreter must accept the preloaded runtime. Homebrew's framework Python
# on macOS does not ("Interceptors are not working"); a uv-managed Python does:
#   uv venv --python 3.12 && make test-python-asan PYTHON=.venv/bin/python
# On Linux with GCC, pass PYTHON_ASAN_CXX=g++.
test-python-asan: ## Run the Python tests against an ASan/UBSan build of the extension.
	@$(PYTHON) test/scripts/run_python_asan.py --cxx "$(PYTHON_ASAN_CXX)" \
		--build-dir "$(PYTHON_ASAN_BUILD_DIR)" --jobs $(JOBS) -- $(PYTHON_ASAN_PYTEST_ARGS)

# The oracle-backed Python tests (#1177, #1181, #1200, #1225), the property
# tests on generated networks (#1252), slow sweeps included, and the
# serial-against-threaded comparison (#1258), all with
# PYTHON_THREADS_NUM_THREADS threads, against the installed extension. Fails
# if that extension has no OpenMP. SLURM_CPUS_PER_TASK would outrank the
# budget, so it is unset.
test-python-threads: ## Run the oracle-backed Python tests and the thread comparison with 4 threads.
	@env -u SLURM_CPUS_PER_TASK INFOMAP_NUM_THREADS=$(PYTHON_THREADS_NUM_THREADS) \
		INFOMAP_TEST_REQUIRE_OPENMP=1 \
		$(PYTEST) --run-slow $(PYTEST_ARGS) $(PYTHON_THREADS_TESTS)

# Every Python test marked slow, wherever it lives, and nothing else (#1252).
# Single-threaded: test-python-threads runs the same sweeps with 4 threads.
test-python-slow: ## Run every Python test marked slow, single-threaded.
	@env -u SLURM_CPUS_PER_TASK INFOMAP_NUM_THREADS=1 \
		$(PYTEST) --run-slow -m slow $(PYTEST_ARGS) $(PYTHON_TEST_DIR)

# CRAN's additional checks, approximated without a sanitizer-built R: the R
# package's tests, Rd examples and examples/R under ASan/UBSan (the package built
# instrumented, the runtime preloaded into R), or under valgrind (Linux only).
# Both install into build/R-<mode>/lib, not the user library.
# On Linux, R_SANITIZER_CXX=g++ matches R's own compiler and CRAN's gcc-ASAN.
test-r-asan: ## Run the R tests and examples against an ASan/UBSan build.
	@$(PYTHON) test/scripts/run_r_sanitizers.py --mode asan --cxx "$(R_SANITIZER_CXX)" \
		--r "$(R)" --jobs $(JOBS)

test-r-valgrind: ## Run the R tests and examples under valgrind (Linux).
	@$(PYTHON) test/scripts/run_r_sanitizers.py --mode valgrind --r "$(R)" --jobs $(JOBS)

# Build and briefly run a libFuzzer harness (Clang only; opt-in via
# INFOMAP_BUILD_FUZZERS, kept out of the default build/ctest).
# FUZZ_TARGET=intake (default) feeds bytes through buildNetworkFromInput, which
# routes JSON vs Pajek, so the single target covers both parsers.
# FUZZ_TARGET=run reads an option header and a network and runs Infomap with the
# flow invariants on; its seeds are the same fixtures behind a few option
# headers (test/fuzz/seed_run_corpus.sh).
# FUZZ_TARGET=cluster reads an option header and a .clu, .tree or .ftree file and
# runs it on one of a few fixed networks; its seeds are the cluster fixtures and
# Infomap's own output for those networks (test/fuzz/seed_cluster_corpus.sh).
# New inputs land in FUZZ_CORPUS_DIR,
# findings (crash-*/timeout-*/leak-*, prefixed run- or cluster- for those targets) under
# FUZZ_BUILD_DIR. Tune the run length with FUZZ_SECONDS (CI uses a larger budget
# than the default smoke) and pass extra libFuzzer flags in FUZZ_ARGS, e.g.
# FUZZ_ARGS=-fork=4.
fuzz: ## Build and run a libFuzzer harness (FUZZ_TARGET=intake|run|cluster, Clang only).
	@$(call cmake_configure,$(FUZZ_BUILD_DIR),$(CMAKE_GENERATOR),$(FUZZ_CXX), \
		-DBUILD_TESTING=OFF \
		-DINFOMAP_MODE=debug \
		-DINFOMAP_USE_OPENMP=OFF \
		-DINFOMAP_BUILD_FUZZERS=ON)
	@"$(CMAKE)" --build $(FUZZ_BUILD_DIR) --target fuzz_$(FUZZ_TARGET) --parallel $(JOBS)
	@mkdir -p $(FUZZ_CORPUS_DIR)
	@$(call write_seeds_$(FUZZ_TARGET),$(FUZZ_BUILD_DIR))
	@ASAN_OPTIONS=strict_string_checks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
		$(FUZZ_BUILD_DIR)/fuzz_$(FUZZ_TARGET) \
			-max_total_time=$(FUZZ_SECONDS) -max_len=$(FUZZ_MAX_LEN) $(call fuzz_options,$(FUZZ_TARGET)) \
			-artifact_prefix=$(FUZZ_ARTIFACT_PREFIX) -print_final_stats=1 $(FUZZ_ARGS) \
			$(FUZZ_CORPUS_DIR) $(call fuzz_seeds,$(FUZZ_TARGET),$(FUZZ_BUILD_DIR))

# A one-off coverage map (#1171): which branches no test, CLI check, Python
# test or fuzz input reaches. Not a gate. Clang source-based coverage over a
# debug build, without OpenMP unless COVERAGE_OPENMP=1 (the fuzz targets want
# it off, so pair it with COVERAGE_FUZZ_SECONDS=0). The fuzz targets run for
# COVERAGE_FUZZ_SECONDS each from the same seeds as make fuzz; with them on,
# the build carries their ASan/UBSan too, so the tests run under the
# sanitizers. Failing tests do not stop the report. Writes
# $(COVERAGE_BUILD_DIR)/report/index.html and summary.txt (per file in src/).
coverage: ## Build a one-off llvm-cov coverage map of src/ (tests, CLI, fuzz).
	@$(call cmake_configure,$(COVERAGE_BUILD_DIR),$(CMAKE_GENERATOR),$(COVERAGE_CXX), \
		-DCMAKE_BUILD_TYPE=Debug \
		-DINFOMAP_MODE=debug \
		-DINFOMAP_USE_OPENMP=$(call cmake_bool,$(COVERAGE_OPENMP)) \
		-DINFOMAP_ENABLE_COVERAGE=ON \
		-DINFOMAP_BUILD_FUZZERS=$(if $(filter-out 0,$(COVERAGE_FUZZ_SECONDS)),ON,OFF) \
		$(TEST_CMAKE_ARGS))
	@"$(CMAKE)" --build $(COVERAGE_BUILD_DIR) --target $(CMAKE_TEST_TARGET) \
		$(if $(filter-out 0,$(COVERAGE_FUZZ_SECONDS)),fuzz_intake fuzz_run fuzz_cluster,) --parallel $(JOBS)
	@rm -rf $(COVERAGE_BUILD_DIR)/profiles $(COVERAGE_BUILD_DIR)/report
	@mkdir -p $(COVERAGE_BUILD_DIR)/profiles
	@LLVM_PROFILE_FILE="$(abspath $(COVERAGE_BUILD_DIR))/profiles/ctest-%p.profraw" \
		"$(CTEST)" --test-dir $(COVERAGE_BUILD_DIR) --output-on-failure $(CTEST_ARGS) \
		|| printf "%s\n" "coverage: some tests failed; the report covers what ran."
ifneq ($(COVERAGE_FUZZ_SECONDS),0)
	@$(call write_seeds_run,$(COVERAGE_BUILD_DIR))
	@$(call write_seeds_cluster,$(COVERAGE_BUILD_DIR))
	@for target in intake run cluster; do \
		case $$target in $(foreach target,intake run cluster,\
			($(target)) seeds="$(call fuzz_seeds,$(target),$(COVERAGE_BUILD_DIR))"; \
				options="-max_len=$(FUZZ_MAX_LEN_$(target)) $(call fuzz_options,$(target))" ;;) \
		esac; \
		mkdir -p $(COVERAGE_BUILD_DIR)/corpus-$$target $(COVERAGE_BUILD_DIR)/artifacts; \
		printf "%s\n" "coverage: fuzzing $$target for $(COVERAGE_FUZZ_SECONDS)s"; \
		LLVM_PROFILE_FILE="$(abspath $(COVERAGE_BUILD_DIR))/profiles/fuzz-$$target-%p.profraw" \
			$(COVERAGE_BUILD_DIR)/fuzz_$$target -max_total_time=$(COVERAGE_FUZZ_SECONDS) \
			$$options \
			-artifact_prefix=$(COVERAGE_BUILD_DIR)/artifacts/$$target- $(COVERAGE_FUZZ_ARGS) \
			$(COVERAGE_BUILD_DIR)/corpus-$$target $$seeds > $(COVERAGE_BUILD_DIR)/fuzz-$$target.log 2>&1 \
			|| printf "%s\n" "coverage: fuzz_$$target exited non-zero, see $(COVERAGE_BUILD_DIR)/fuzz-$$target.log"; \
	done
endif
ifeq ($(COVERAGE_PYTHON),1)
	@rm -rf $(COVERAGE_BUILD_DIR)/python && mkdir -p $(COVERAGE_BUILD_DIR)/python
	@cp -R interfaces/python/src/infomap $(COVERAGE_BUILD_DIR)/python/
	@rm -f $(COVERAGE_BUILD_DIR)/python/infomap/_infomap*.so
	@CC="$(COVERAGE_CC)" CXX="$(COVERAGE_CXX)" MODE=debug OPENMP=$(COVERAGE_OPENMP) INFOMAP_BUILD_JOBS="$(JOBS)" \
		CXXFLAGS="$(COVERAGE_FLAGS)" LDFLAGS="-fprofile-instr-generate" \
		$(PYTHON) setup.py -q build_ext --build-lib $(COVERAGE_BUILD_DIR)/python --build-temp $(COVERAGE_BUILD_DIR)/python-obj
	@PYTHONPATH="$(abspath $(COVERAGE_BUILD_DIR))/python" \
		LLVM_PROFILE_FILE="$(abspath $(COVERAGE_BUILD_DIR))/profiles/python-%p.profraw" \
		$(PYTEST) -q -p no:cacheprovider $(PYTEST_ARGS) $(PYTHON_TEST_DIR) \
		|| printf "%s\n" "coverage: some Python tests failed; the report covers what ran."
endif
	@"$(LLVM_PROFDATA)" merge -sparse $(COVERAGE_BUILD_DIR)/profiles/*.profraw -o $(COVERAGE_BUILD_DIR)/coverage.profdata
	@objects="$(COVERAGE_BUILD_DIR)/Infomap"; \
	for f in $(COVERAGE_BUILD_DIR)/infomap_cpp_*_tests \
		$(if $(filter-out 0,$(COVERAGE_FUZZ_SECONDS)),$(COVERAGE_BUILD_DIR)/fuzz_intake $(COVERAGE_BUILD_DIR)/fuzz_run $(COVERAGE_BUILD_DIR)/fuzz_cluster) \
		$(if $(filter 1,$(COVERAGE_PYTHON)),$(COVERAGE_BUILD_DIR)/python/infomap/_infomap*.so); do \
		if [ -f "$$f" ]; then objects="$$objects -object $$f"; fi; \
	done; \
	cov_args="$$objects -instr-profile=$(COVERAGE_BUILD_DIR)/coverage.profdata"; \
	"$(LLVM_COV)" show $$cov_args -format=html -show-branches=count -output-dir=$(COVERAGE_BUILD_DIR)/report $(CURDIR)/src && \
	"$(LLVM_COV)" report $$cov_args -show-branch-summary $(CURDIR)/src > $(COVERAGE_BUILD_DIR)/summary.txt && \
	tail -n 1 $(COVERAGE_BUILD_DIR)/summary.txt && \
	printf "%s\n" "coverage: $(COVERAGE_BUILD_DIR)/report/index.html and $(COVERAGE_BUILD_DIR)/summary.txt"

bench-correctness: ## Run a debug build over the benchmark networks and re-score every tree.
	@mkdir -p $(dir $(BENCH_CORRECTNESS_BINARY))
	@$(MAKE) build-native MODE=debug OPENMP=0 NATIVE_BINARY=$(BENCH_CORRECTNESS_BINARY)
	@$(PYTHON) scripts/benchmarks/run_correctness_sweep.py --binary $(BENCH_CORRECTNESS_BINARY) $(BENCH_CORRECTNESS_ARGS)

bench-python: ## Run the nightly-style Python benchmark harness.
	@mkdir -p $(dir $(BENCHMARK_OUTPUT))
	@$(PYTHON) scripts/benchmarks/run_python_benchmarks.py --output $(BENCHMARK_OUTPUT) $(if $(BENCHMARK_SUMMARY),--summary $(BENCHMARK_SUMMARY),)

bench-native: ## Run the native benchmark and memory baseline harness.
	$(warn_cmake_build_type_mismatch)
	$(configure_native_cmake)
	@"$(CMAKE)" --build $(CMAKE_TEST_BUILD_DIR) --target $(NATIVE_BENCHMARK_TARGET) --parallel $(JOBS)
	@mkdir -p $(dir $(NATIVE_BENCHMARK_OUTPUT))
	@$(PYTHON) scripts/benchmarks/run_native_benchmarks.py \
		--binary $(CMAKE_TEST_BUILD_DIR)/$(NATIVE_BENCHMARK_TARGET) \
		--output $(NATIVE_BENCHMARK_OUTPUT) \
		--profile $(NATIVE_BENCHMARK_PROFILE) \
		--repeats $(NATIVE_BENCHMARK_REPEATS) \
		--warmup-runs $(NATIVE_BENCHMARK_WARMUP_RUNS) \
		--iterations $(NATIVE_BENCHMARK_ITERATIONS) \
		$(if $(NATIVE_BENCHMARK_FLAGS),--flags "$(NATIVE_BENCHMARK_FLAGS)",) \
		$(if $(NATIVE_BENCHMARK_GENERATED_DIR),--generated-dir $(NATIVE_BENCHMARK_GENERATED_DIR),) \
		$(if $(NATIVE_BENCHMARK_SUMMARY),--summary $(NATIVE_BENCHMARK_SUMMARY),)
