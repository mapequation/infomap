##@ Python

PYTHON_SWIG_PY := interfaces/python/src/infomap/_swig.py
PYTHON_SWIG_CPP := interfaces/python/generated/infomap_wrap.cpp
SPHINX_SOURCE_DIR := interfaces/python/source
SPHINX_TARGET_DIR ?= docs
DOCS_BUILD_DIR ?= build/docs-site
DOCS_SYNC_ARGS := -a --delete
PYTHON_TEST_DIR := test/python
NOTEBOOK_DIR := examples/notebooks
NOTEBOOK_TIMEOUT ?= 300
# Lint/format the whole package source tree plus the examples. Ruff skips the
# SWIG-generated _swig.py via the extend-exclude in pyproject.toml.
PYTHON_LINT_TARGETS := \
	interfaces/python/src/infomap \
	examples/python
PYTHON_FORMAT_TARGETS := \
	interfaces/python/src/infomap \
	examples/python \
	test/python
PYTEST_ARGS ?=
PYTHON_DIST_DIR := dist/python
PYPI_DIR := $(PYTHON_DIST_DIR)
PYPI_SDIST := $(shell find $(PYPI_DIR) -name "*.tar.gz" 2>/dev/null)
# Route Python extension compiles through ccache too (the native build already
# does via CXX_COMPILE). distutils shlex-splits CC/CXX, so a "ccache c++" launcher
# prefix works. Skipped on Windows (MSVC `cl`), matching the native build.
ifeq ($(filter Windows_NT,$(OS)),)
PYTHON_BUILD_CXX ?= $(LAUNCH_PREFIX)$(CXX)
else
PYTHON_BUILD_CXX ?= cl
endif
PYTHON_BUILD_CC ?= $(PYTHON_BUILD_CXX)
PYTHON_BUILD_ENV = \
	CC="$(PYTHON_BUILD_CC)" CXX="$(PYTHON_BUILD_CXX)" MODE="$(MODE)" OPENMP="$(OPENMP)" \
	FEATURES="$(FEATURES)" INFOMAP_BUILD_JOBS="$(JOBS)" \
	CPPFLAGS="$(CPPFLAGS)" CXXFLAGS="$(CXXFLAGS)" LDFLAGS="$(LDFLAGS)" \
	$(if $(MACOSX_DEPLOYMENT_TARGET),MACOSX_DEPLOYMENT_TARGET="$(MACOSX_DEPLOYMENT_TARGET)")

.PHONY: \
	build-python \
	build-python-swig \
	clean-python-build-cache \
	test-python-swig-freshness \
	dev-python-install \
	dev-python-notebooks-install \
	test-python \
	test-python-unit \
	test-python-doctest \
	test-python-typecheck \
	test-python-typecheck-core \
	test-python-examples \
	test-python-notebooks-smoke \
	test-python-notebooks-full \
	build-docs \
	_build-docs-site \
	docs-serve \
	check-docs-links \
	clean-python \
	format-python \
	release-python-dist \
	release-python-testpypi \
	release-python-pypi

build-python: ## Build a Python wheel from the repo root using pyproject metadata.
	@$(MAKE) --no-print-directory clean-python-build-cache
	@mkdir -p $(PYTHON_DIST_DIR)
	@$(PYTHON_BUILD_ENV) $(PYTHON) -m build --wheel --outdir $(PYTHON_DIST_DIR) .

clean-python-build-cache:
	@find build -maxdepth 1 -type d \( -name 'bdist.*' -o -name 'lib.*' \) -exec rm -rf {} + 2>/dev/null || true

build-python-swig: ## Regenerate the tracked SWIG wrapper outputs for Python maintainers.
	@SWIG="$(SWIG)" $(PYTHON) scripts/generate_python_swig.py --python-out $(PYTHON_SWIG_PY) --cpp-out $(PYTHON_SWIG_CPP)

test-python-swig-freshness: ## Verify tracked SWIG outputs are up to date.
	@SWIG="$(SWIG)" $(PYTHON) scripts/generate_python_swig.py --check --python-out $(PYTHON_SWIG_PY) --cpp-out $(PYTHON_SWIG_CPP)

# Extras installed by dev-python-install. Defaults to the full local dev set;
# CI test jobs override it (e.g. PYTHON_DEV_EXTRAS=test,examples) to skip docs.
PYTHON_DEV_EXTRAS ?= test,docs,examples

dev-python-install: ## Install the built Python package in editable mode.
	$(PYTHON_BUILD_ENV) $(PIP) install -e ".[$(PYTHON_DEV_EXTRAS)]"

dev-python-notebooks-install: ## Install notebook execution dependencies.
	$(PYTHON_BUILD_ENV) $(PIP) install -e .[notebooks]

test-python: test-python-unit test-python-doctest test-python-examples ## Run the full Python verification suite.
	@true

test-python-unit: ## Run pytest for test/python.
	@$(PYTEST) $(PYTEST_ARGS) $(PYTHON_TEST_DIR)

test-python-doctest: ## Run Python doctests and ruff checks for the installed package.
	@$(RUFF) check $(PYTHON_LINT_TARGETS)
	@tmp_dir="$$(mktemp -d 2>/dev/null || mktemp -d -t infomap-doctest)"; \
	trap 'rm -rf "$$tmp_dir"' EXIT; \
	cp examples/networks/*.net "$$tmp_dir"/; \
	cd "$$tmp_dir" && $(PYTEST) --doctest-modules -q \
		$$(grep -rl --include='*.py' --exclude=_swig.py '>>> ' "$(CURDIR)/interfaces/python/src/infomap")

test-python-examples: ## Run the Python example smoke tests.
	@cd examples/python && for f in *.py; do $(PYTHON) "$$f" > /dev/null || exit 1; done

# Static type check of the hand-written package. Config + scope (include the
# package, exclude the SWIG-generated _swig.py) live in [tool.pyright] in
# pyproject.toml. Not part of the default `test-python` aggregate -- gated in
# CI's full-suite Python leg, where the [test]+[examples] extras pin the
# optional-dep set and pyright itself is version-pinned, so the diagnostics
# are reproducible there. Optional-dep upgrades that surface new diagnostics
# show up in the corresponding dependabot PR, which is where they belong.
test-python-typecheck: ## Type-check the whole Python package with pyright.
	@$(PYRIGHT)

# Type check only the core API/algorithm surface, excluding the optional
# third-party integration adapters (io/, tl/) whose pyright diagnostics vary
# with which optional deps + stub packages are installed. Used by the pre-push
# hook so the gate is deterministic across dev machines;
# the full-scope check above covers everything in CI's full-suite leg. Scope
# lives in interfaces/python/pyrightconfig-core.json.
test-python-typecheck-core: ## Type-check the core Python surface (pre-push scope).
	@$(PYRIGHT) -p interfaces/python/pyrightconfig-core.json

test-python-notebooks-smoke: ## Run PR-safe tutorial notebook smoke tests with nbmake.
	@cd $(NOTEBOOK_DIR) && $(PYTHON) ../../scripts/notebook_manifest.py --manifest notebooks.toml --suite smoke --print0 | \
		xargs -0 $(PYTEST) --nbmake --nbmake-timeout=$(NOTEBOOK_TIMEOUT)

test-python-notebooks-full: ## Run all CI-maintained tutorial notebooks with nbmake.
	@cd $(NOTEBOOK_DIR) && $(PYTHON) ../../scripts/notebook_manifest.py --manifest notebooks.toml --suite full --print0 | \
		xargs -0 $(PYTEST) --nbmake --nbmake-timeout=$(NOTEBOOK_TIMEOUT)

define BUILD_DOCS_SITE
set -e; \
mkdir -p "$(1)"; \
$(SPHINX_BUILD) $(SPHINXOPTS) -b html "$(SPHINX_SOURCE_DIR)" "$(1)"; \
searchindex="$(1)/searchindex.js"; \
if [ -f "$$searchindex" ] && [ -n "$$(tail -c 1 "$$searchindex" 2>/dev/null)" ]; then \
	printf '\n' >> "$$searchindex"; \
fi; \
rm -rf "$(1)/.doctrees"
endef

_build-docs-site:
	@$(call BUILD_DOCS_SITE,$(SPHINX_TARGET_DIR))

build-docs: build-native dev-python-install ## Build the Python docs site into docs/ after installing the local package.
	@rm -rf "$(DOCS_BUILD_DIR)"
	@$(call BUILD_DOCS_SITE,$(DOCS_BUILD_DIR))
	mkdir -p docs; \
	rsync $(DOCS_SYNC_ARGS) "$(DOCS_BUILD_DIR)/" docs/

# Live-reloading docs preview for local editing: rebuilds and refreshes the
# browser on save. Builds leniently (SPHINXOPTS, i.e. build-docs's -W, is not
# passed, so an in-progress warning does not abort the loop); myst-nb's
# execution cache means unchanged notebooks are not re-run. Shares build-docs's
# prereqs so the first build works, then autobuild handles reloads. Override
# host/port etc. via DOCS_SERVE_ARGS (e.g. --port 8001).
DOCS_SERVE_ARGS ?=
docs-serve: build-native dev-python-install ## Live-reloading local docs preview (sphinx-autobuild; builds leniently).
	@$(SPHINX_AUTOBUILD) -b html "$(SPHINX_SOURCE_DIR)" "$(DOCS_BUILD_DIR)/_serve" \
		--open-browser $(DOCS_SERVE_ARGS)

# Verify external links resolve. Hits the network, so run it on demand or on a
# schedule rather than as a blocking per-PR gate; DOI hosts that 403 the bot are
# skipped via linkcheck_ignore in conf.py.
check-docs-links: build-native dev-python-install ## Verify external documentation links resolve (linkcheck; hits the network).
	@$(SPHINX_BUILD) -b linkcheck "$(SPHINX_SOURCE_DIR)" "$(DOCS_BUILD_DIR)/_linkcheck"

clean-python: ## Remove Python build outputs.
	$(RM) -r dist/python interfaces/python/src/infomap.egg-info interfaces/python/src/infomap/_infomap*.so \
		interfaces/python/src/infomap/*.pyd build/python-asan $(DOCS_BUILD_DIR)
	@find build -maxdepth 1 -type d \( -name 'bdist.*' -o -name 'lib.*' -o -name 'temp.*' \) -exec rm -rf {} + 2>/dev/null || true

format-python: ## Rewrite Python sources with Ruff.
	$(RUFF) format $(PYTHON_FORMAT_TARGETS)

release-python-dist: ## Build local sdist and wheel artifacts from the repo root.
	@$(MAKE) --no-print-directory clean-python-build-cache
	@mkdir -p $(PYTHON_DIST_DIR)
	@$(PYTHON_BUILD_ENV) $(PYTHON) -m build --sdist --wheel --outdir $(PYTHON_DIST_DIR) .

release-python-testpypi: ## Publish the built distributions to TestPyPI.
	@[ "$(PYPI_SDIST)" ] && echo "Publish dist..." || ( echo "dist files not built"; exit 1 )
	$(PYTHON) -m twine upload -r testpypi --verbose $(PYPI_DIR)/*

release-python-pypi: ## Publish the built distributions to PyPI.
	@[ "$(PYPI_SDIST)" ] && echo "Publish dist..." || ( echo "dist files not built"; exit 1 )
	$(PYTHON) -m twine upload --skip-existing --verbose $(PYPI_DIR)/*
