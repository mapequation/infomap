MAKEFLAGS += --no-builtin-rules
.SUFFIXES:

UNAME_S := $(shell uname -s 2>/dev/null || echo Unknown)
DEFAULT_JOBS := $(shell command -v nproc >/dev/null 2>&1 && nproc || sysctl -n hw.logicalcpu 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
JOBS ?= $(DEFAULT_JOBS)
CCACHE_BIN := $(shell command -v ccache 2>/dev/null || true)
USE_CCACHE ?= $(if $(CCACHE_BIN),1,0)

ifeq ($(filter -j% --jobserver% --jobserver-auth=%,$(MAKEFLAGS)),)
ifneq ($(JOBS),1)
MAKEFLAGS += -j$(JOBS)
endif
endif

CXX ?= c++
AR ?= ar
PYTHON ?= $(shell command -v python 2>/dev/null || command -v python3 2>/dev/null || echo python3)
PYTHON_FOR_BUILD_CONFIG ?= $(shell command -v $(PYTHON) 2>/dev/null || command -v python3 2>/dev/null || true)
PIP ?= $(PYTHON) -m pip
PYTEST ?= $(PYTHON) -m pytest
RUFF ?= $(PYTHON) -m ruff
PYRIGHT ?= $(PYTHON) -m pyright
PRECOMMIT ?= $(PYTHON) -m pre_commit
NPM ?= npm
NODE ?= node
SWIG ?= swig
REQUIRED_SWIG_VERSION = $(shell sed -n 's/^REQUIRED_SWIG_VERSION = "\(.*\)"/\1/p' scripts/swig_outputs.py)
EMXX ?= em++
R ?= R
RSCRIPT ?= Rscript
SPHINX_BUILD_BIN := $(shell command -v sphinx-build 2>/dev/null || true)
SPHINX_BUILD ?= $(if $(SPHINX_BUILD_BIN),$(SPHINX_BUILD_BIN),$(PYTHON) -m sphinx)
SPHINX_AUTOBUILD_BIN := $(shell command -v sphinx-autobuild 2>/dev/null || true)
SPHINX_AUTOBUILD ?= $(if $(SPHINX_AUTOBUILD_BIN),$(SPHINX_AUTOBUILD_BIN),$(PYTHON) -m sphinx_autobuild)
# Treat Sphinx warnings as errors so broken cross-references, missing labels, and
# unresolved autodoc targets fail the build instead of shipping silently.
# --keep-going reports every warning in one pass rather than stopping at the
# first. Override with `make build-docs SPHINXOPTS=` to build leniently offline
# (e.g. when intersphinx inventories are unreachable).
SPHINXOPTS ?= -W --keep-going
# A tool on PATH, else in Homebrew's directories, which a non-login shell may lack
# on PATH, else the bare name, so that the error names the missing tool.
HOMEBREW_BIN_DIRS := /opt/homebrew/bin /opt/homebrew/opt/llvm/bin
find_tool = $(or $(shell command -v $(1) 2>/dev/null),$(firstword $(wildcard $(addsuffix /$(1),$(HOMEBREW_BIN_DIRS)))),$(1))
AIR ?= $(call find_tool,air)
CMAKE ?= $(call find_tool,cmake)
CTEST ?= $(call find_tool,ctest)
CLANG_FORMAT ?= $(call find_tool,clang-format)
CLANG_TIDY ?= $(call find_tool,clang-tidy)
CLANGD ?= $(call find_tool,clangd)
NINJA ?= $(call find_tool,ninja)

MODE ?= release
OPENMP ?= 1
NATIVE_ARCH ?= 0
FEATURES ?=

empty :=
space := $(empty) $(empty)

VALID_MODES := release debug
VALID_OPENMP := 0 1
VALID_NATIVE_ARCH := 0 1

ifeq ($(filter $(MODE),$(VALID_MODES)),)
$(error MODE must be one of: $(VALID_MODES))
endif

ifeq ($(filter $(OPENMP),$(VALID_OPENMP)),)
$(error OPENMP must be one of: $(VALID_OPENMP))
endif

ifeq ($(filter $(NATIVE_ARCH),$(VALID_NATIVE_ARCH)),)
$(error NATIVE_ARCH must be one of: $(VALID_NATIVE_ARCH))
endif

HEADERS := $(shell find src -name "*.h")
SOURCES := $(shell find src -name "*.cpp")
MK_FILES := $(wildcard mk/*.mk)
BINDING_OPTIONS_SCRIPT := scripts/generate_binding_options.py
BUILD_CONFIG_SCRIPT := scripts/build_config.py
INFOMAP_VENDOR_CPPFLAGS := -Ivendor/nlohmann_json/include -Ivendor/fmt/include

# Resolve the whole build configuration in a single build_config.py invocation
# and `include` the emitted Make assignments (BUILD_CONFIG_* plus NATIVE_CXXFLAGS
# / NATIVE_LDFLAGS). build_config.py probes the compiler (`--version`) and shells
# out to brew, so doing this once per `make` run instead of once per field cuts
# the fixed cost paid by every build, including no-op incremental ones.
#
# Goals that never use the build configuration skip it, so they work without a
# toolchain. For every other goal a missing python3 is an error: the flags have no
# other source, and a build without them would have no optimization and no OpenMP.
GOALS := $(or $(MAKECMDGOALS),$(.DEFAULT_GOAL))
BUILD_CONFIG_NEEDED := $(filter-out help hooks clean% format-% docker-% test-docker-supported,$(GOALS))
BUILD_CONFIG_MK := build/build_config.generated.mk
ifneq ($(BUILD_CONFIG_NEEDED),)
ifeq ($(PYTHON_FOR_BUILD_CONFIG),)
$(error The build flags come from $(BUILD_CONFIG_SCRIPT), which needs python3, and none was found. Install Python 3 or pass PYTHON=/path/to/python3)
endif
# stderr is left attached so a failing resolution surfaces the real diagnostic
# (Python traceback / argparse error) rather than only the generic $(error) below.
BUILD_CONFIG_STATUS := $(shell mkdir -p $(dir $(BUILD_CONFIG_MK)) && CPPFLAGS='$(CPPFLAGS)' CXXFLAGS='$(CXXFLAGS)' LDFLAGS='$(LDFLAGS)' MACOSX_DEPLOYMENT_TARGET='$(MACOSX_DEPLOYMENT_TARGET)' $(PYTHON_FOR_BUILD_CONFIG) $(BUILD_CONFIG_SCRIPT) make-export --mode "$(MODE)" --openmp "$(OPENMP)" --native-arch "$(NATIVE_ARCH)" --features "$(FEATURES)" --compiler "$(CXX)" --platform "$(UNAME_S)" > $(BUILD_CONFIG_MK) && echo ok)
ifneq ($(BUILD_CONFIG_STATUS),ok)
$(error Failed to resolve build configuration via $(BUILD_CONFIG_SCRIPT))
endif
include $(BUILD_CONFIG_MK)
endif
FEATURE_CACHE_KEY := $(if $(BUILD_CONFIG_ENABLED_FEATURES),$(subst $(space),_,$(BUILD_CONFIG_ENABLED_FEATURES)),none)
# The compiler launcher: ccache, or empty. LAUNCH_PREFIX is the same with a space after
# it, to put in front of a compiler.
CCACHE_LAUNCHER := $(if $(filter 1,$(USE_CCACHE)),$(CCACHE_BIN))
LAUNCH_PREFIX := $(if $(CCACHE_LAUNCHER),$(CCACHE_LAUNCHER) )
CXX_COMPILE := $(LAUNCH_PREFIX)$(CXX)

# LTO + GCC: plain `ar` strips the LTO bitcode from .o files, leaving an empty
# static archive. Prefer gcc-ar (which loads the LTO plugin) when both are in
# play. clang's ar handles LTO bitcode natively, so no override is needed there.
# A user-set AR (env, command line, or `override` directive) is respected;
# Make's built-in default (origin == "default") is overridden.
ifeq ($(NATIVE_ARCH),1)
ifeq ($(BUILD_CONFIG_COMPILER_FAMILY),gnu)
# $(origin AR) can be a two-word string ("command line", "environment override").
# Take the first word so the filter catches both single- and two-word origins.
ifeq ($(filter command environment override,$(firstword $(origin AR))),)
GCC_AR_BIN := $(shell command -v gcc-ar 2>/dev/null)
ifneq ($(GCC_AR_BIN),)
AR := $(GCC_AR_BIN)
endif
endif
endif
endif

.PHONY: help doctor dev-bootstrap hooks clean build-binding-options print-parameter-policy

##@ General

# The list is read from the makefiles: a target with "## text" after its
# prerequisites is listed, under the last "##@ heading" above it.
help: ## Show this guide.
	@awk 'BEGIN { FS = ":.*## "; print "Infomap Make targets" } \
		/^##@ / { printf "\n%s\n", substr($$0, 5) } \
		/^[a-z][a-z0-9-]*:.*## / { printf "  %-32s %s\n", $$1, $$2 }' $(MAKEFILE_LIST)
	@printf "%s\n" \
		"" \
		"Examples" \
		"  make build-native MODE=debug OPENMP=0" \
		"  make build-native JOBS=1" \
		"  make build-native NATIVE_ARCH=1                   # -march=native + LTO + unroll (non-portable)" \
		"  make build-native NATIVE_ARCH=1 FEATURES=simd-log # plus inlined SIMD log2 (arm64 Neon / x86_64 AVX2+FMA)" \
		"  make build-python dev-python-install test-python-unit" \
		"  make build-js test-js"

build-binding-options: build-native ## Regenerate Python, R, and TypeScript option APIs from C++ metadata.
	@$(PYTHON_FOR_BUILD_CONFIG) $(BINDING_OPTIONS_SCRIPT) --infomap-bin ./Infomap --output-root .

# Render the 3.0 parameter-policy surface matrix (issue #755) as Markdown.
print-parameter-policy: build-native ## Render the parameter-policy surface matrix as Markdown.
	@$(PYTHON_FOR_BUILD_CONFIG) scripts/render_parameter_policy.py --binary ./Infomap

doctor: ## Inspect tool availability and active build flags.
	@printf "%s\n" "Infomap doctor" ""
	@printf "Platform: %s\n" "$(UNAME_S)"
	@printf "Mode: MODE=%s OPENMP=%s NATIVE_ARCH=%s FEATURES=%s\n" "$(MODE)" "$(OPENMP)" "$(NATIVE_ARCH)" "$(if $(BUILD_CONFIG_ENABLED_FEATURES),$(BUILD_CONFIG_ENABLED_FEATURES),none)"
	@printf "Policy: MODE drives Infomap optimization/debug flags for native, Python, and CMake targets.\n"
	@printf "Opt-ins: NATIVE_ARCH=1 enables -march=native+LTO+unroll; FEATURES=simd-log enables inlined SIMD log2 (arm64 Neon or x86_64 AVX2+FMA). Both produce non-portable binaries.\n"
	@printf "Mode detail: %s\n" "$(if $(filter debug,$(MODE)),$(if $(filter msvc,$(BUILD_CONFIG_COMPILER_FAMILY)),debug => /Od /Zi,debug => -O0 -g),$(if $(filter msvc,$(BUILD_CONFIG_COMPILER_FAMILY)),release => /O2,release => -O3))"
	@printf "CMake detail: CMAKE_BUILD_TYPE=%s is kept for generator/output behavior; MODE still owns Infomap compile flags.\n" "$(CMAKE_BUILD_TYPE)"
	@printf "Parallel jobs: %s\n" "$(JOBS)"
	@printf "ccache: %s\n" "$(or $(CCACHE_LAUNCHER),disabled)"
	@printf "make: %s\n" "$$(command -v $(MAKE) 2>/dev/null || echo missing)"
	@printf "cxx (%s): %s\n" "$(CXX)" "$$(command -v $(CXX) 2>/dev/null || echo missing)"
	@printf "python (%s): %s\n" "$(PYTHON)" "$$(command -v $(PYTHON) 2>/dev/null || echo missing)"
	@printf "python build module: %s\n" "$$($(PYTHON) -c 'from importlib.metadata import version; print(version(\"build\"))' 2>/dev/null || echo 'missing (pip install build)')"
	@printf "swig (%s): %s\n" "$(SWIG)" "$$(command -v $(SWIG) 2>/dev/null || echo missing)"
	@printf "swig version: %s\n" "$$($(SWIG) -version 2>/dev/null | sed -nE 's/.*SWIG Version[[:space:]]+([0-9.]+).*/\1/p' | head -1 || echo unknown) (tracked wrappers require $(REQUIRED_SWIG_VERSION))"
	@printf "R (%s): %s\n" "$(R)" "$$(command -v $(R) 2>/dev/null || echo missing)"
	@printf "R version: %s\n" "$$($(R) --version 2>/dev/null | sed -nE 's/^R version ([0-9.]+).*/\1/p' | head -1 || echo missing)"
	@printf "Rscript (%s): %s\n" "$(RSCRIPT)" "$$(command -v $(RSCRIPT) 2>/dev/null || echo missing)"
	@printf "air (%s): %s\n" "$(AIR)" "$$(command -v $(AIR) 2>/dev/null || echo missing)"
	@printf "air version: %s\n" "$$($(AIR) --version 2>/dev/null || echo missing)"
	@printf "R packages:\n"
	@if command -v $(RSCRIPT) >/dev/null 2>&1; then \
		for pkg in R6 methods roxygen2 rcmdcheck testthat igraph tibble; do \
			ver=$$($(RSCRIPT) -e "cat(as.character(packageVersion('$$pkg')))" 2>/dev/null); \
			if [ -n "$$ver" ]; then \
				printf "  %-10s %s\n" "$$pkg" "$$ver"; \
			else \
				printf "  %-10s missing (Rscript -e 'install.packages(\"%s\")')\n" "$$pkg" "$$pkg"; \
			fi; \
		done; \
	else \
		printf "  Rscript not available; cannot probe R packages\n"; \
	fi
	@printf "node (%s): %s\n" "$(NODE)" "$$(command -v $(NODE) 2>/dev/null || echo missing)"
	@printf "npm (%s): %s\n" "$(NPM)" "$$(command -v $(NPM) 2>/dev/null || echo missing)"
	@printf "sphinx (%s): %s\n" "$(SPHINX_BUILD)" "$(if $(SPHINX_BUILD_BIN),$(SPHINX_BUILD_BIN),python -m sphinx)"
	@printf "cmake (%s): %s\n" "$(CMAKE)" "$$(command -v $(CMAKE) 2>/dev/null || echo missing)"
	@printf "ctest (%s): %s\n" "$(CTEST)" "$$(command -v $(CTEST) 2>/dev/null || echo missing)"
	@printf "clang-format (%s): %s\n" "$(CLANG_FORMAT)" "$$(command -v $(CLANG_FORMAT) 2>/dev/null || echo missing)"
	@printf "clang-tidy (%s): %s\n" "$(CLANG_TIDY)" "$$(command -v $(CLANG_TIDY) 2>/dev/null || echo missing)"
	@printf "clangd (%s): %s\n" "$(CLANGD)" "$$(command -v $(CLANGD) 2>/dev/null || echo missing)"
	@printf "ninja (%s): %s\n" "$(NINJA)" "$$(command -v $(NINJA) 2>/dev/null || echo missing)"
	@printf "compile_commands.json: %s\n" "$$([ -e compile_commands.json ] && printf present || printf missing)"
	@printf "em++ (%s): %s\n" "$(EMXX)" "$$(command -v $(EMXX) 2>/dev/null || echo missing)"
	@printf "NATIVE_CXXFLAGS=%s\n" "$(NATIVE_CXXFLAGS)"
	@printf "NATIVE_LDFLAGS=%s\n" "$(NATIVE_LDFLAGS)"
	@if [ "$(UNAME_S)" = "Darwin" ]; then \
		printf "brew prefix: %s\n" "$(if $(BUILD_CONFIG_BREW_PREFIX),$(BUILD_CONFIG_BREW_PREFIX),missing)"; \
		printf "libomp prefix: %s\n" "$(if $(BUILD_CONFIG_LIBOMP_PREFIX),$(BUILD_CONFIG_LIBOMP_PREFIX),missing)"; \
		printf "deployment target: %s\n" "$(if $(BUILD_CONFIG_DEPLOYMENT_TARGET),$(BUILD_CONFIG_DEPLOYMENT_TARGET),unset)"; \
		printf "Apple clang++ (for R workaround): %s\n" "$$([ -x /usr/bin/clang++ ] && /usr/bin/clang++ --version 2>/dev/null | head -1 || echo 'missing (xcode-select --install)')"; \
	fi

dev-bootstrap: ## Install Python dev dependencies, run npm ci, and install git hooks.
	@$(PIP) install -e '.[test,docs,examples,release]'
	@$(NPM) ci
	@$(MAKE) --no-print-directory hooks
	@printf "%s\n" \
		"Bootstrap complete." \
		"Next steps:" \
		"  make build-native" \
		"  make build-python dev-python-install" \
		"  make test-fast"

# Install the pre-commit git hooks. Idempotent; safe to re-run. Never fails the
# build: a native-only checkout may not have pre-commit yet, and a repo with
# core.hooksPath set (pre-commit refuses to auto-install there) can still lint
# via `pre-commit run --all-files` or CI.
#
# Which hooks get written is `default_install_hook_types` in
# .pre-commit-config.yaml, not flags here -- an explicit --hook-type overrides
# that list, so the two would silently drift apart.
hooks: ## Install the git hooks (lint/format on commit).
	@if ! $(PRECOMMIT) --version >/dev/null 2>&1; then \
		printf "pre-commit not installed; run 'make dev-bootstrap' or 'pip install pre-commit'.\n"; \
	elif $(PRECOMMIT) install >/dev/null 2>&1; then \
		printf "git hooks installed (pre-commit, pre-push, commit-msg).\n"; \
	else \
		printf "pre-commit is installed but the git hook was not auto-installed:\n"; \
		printf "  core.hooksPath is set (%s), so pre-commit refuses to manage it.\n" "$$(git config core.hooksPath)"; \
		printf "  Run 'git config --unset core.hooksPath && make hooks', or just use\n"; \
		printf "  'pre-commit run --all-files' / rely on CI.\n"; \
	fi

clean: clean-native clean-python clean-r clean-js ## Remove all build outputs, but not the fuzz corpus in build/fuzz.
	@true
