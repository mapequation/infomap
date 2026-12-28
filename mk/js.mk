##@ JavaScript

WORKER_FILENAME := infomap.worker.js
JS_WORKER_TARGET := build/js/$(WORKER_FILENAME)
# Node builds: a MEMFS library artifact (in-memory, quiet) backs the
# @mapequation/infomap/node API, and a NODERAWFS artifact (real files) backs the
# `infomap` bin. Both are MODULARIZE'd ES modules with the wasm inlined
# (SINGLE_FILE) so each ships as a single self-contained file.
JS_NODE_TARGET := build/js/infomap.node.mjs
JS_CLI_TARGET := build/js/infomap.cli.mjs
JS_NODE_TEST := interfaces/js/test/node/test-node.mjs
JS_OBJECT_DIR := build/js/obj
JS_OBJECTS := $(SOURCES:src/%.cpp=$(JS_OBJECT_DIR)/%.o)
# -std tracks build_config.py via BUILD_CONFIG_CXX_STANDARD (exported by
# common.mk), so the wasm builds stay on the same C++ standard as the native
# and Python builds. -O3 is intentionally fixed: the published JS artifacts are
# always release-optimized regardless of MODE.
# Exceptions are caught by WebAssembly itself. Emscripten's default support calls
# out to JavaScript for every call that may throw, which costs about a quarter of
# the run time. The legacy instructions run in Chrome 95, Firefox 100, Safari 15.2
# and Node 17; the later standard ones need browsers from 2024 and 2025.
EMXX_FLAGS := -std=$(BUILD_CONFIG_CXX_STANDARD) -O3 -fwasm-exceptions -s WASM_LEGACY_EXCEPTIONS=1
EMXX_LINK_FLAGS := $(EMXX_FLAGS) -s SINGLE_FILE=1 -s ALLOW_MEMORY_GROWTH=1
EMXX_NODE_LINK_FLAGS := $(EMXX_LINK_FLAGS) -s ENVIRONMENT=node -s MODULARIZE=1 -s EXPORT_ES6=1 -s INVOKE_RUN=0 -s EXIT_RUNTIME=0
PRE_WORKER_MODULE := interfaces/js/pre-worker-module.js
PRE_NODE_MODULE := interfaces/js/pre-node-module.js
JS_METADATA_DIR := interfaces/js/generated
JS_PARAMETERS_JSON := $(JS_METADATA_DIR)/parameters.json
JS_OUTPUT_FORMATS_JSON := $(JS_METADATA_DIR)/output-formats.json
JS_METADATA_FILES := $(JS_PARAMETERS_JSON)
JS_WORKER_OUTPUT_FORMATS := build/js/output-formats-worker.js
PRE_WORKER_MODULES := $(JS_WORKER_OUTPUT_FORMATS) $(PRE_WORKER_MODULE)
NPM_STAGE_DIR := dist/npm/package
NPM_UNPACK_DIR := dist/npm/unpacked
NPM_PACK_JSON := dist/npm/npm-pack.json

.PHONY: build-js build-js-metadata test-js-metadata test-js build-node test-node clean-js format-js

build-js: $(JS_WORKER_TARGET) $(JS_NODE_TARGET) $(JS_CLI_TARGET) $(JS_METADATA_FILES) ## Build the JS worker bundle and npm package assets from tracked metadata.
	$(RM) -r $(NPM_STAGE_DIR)
	@mkdir -p $(NPM_STAGE_DIR)
	$(NPM) run build:package
	@$(PYTHON_FOR_BUILD_CONFIG) scripts/prepare_npm_package.py --source-package package.json --readme interfaces/js/README.md --readme-rst README.rst --license LICENSE_GPLv3.txt --node-module $(JS_NODE_TARGET) --cli-module $(JS_CLI_TARGET) --output-dir $(NPM_STAGE_DIR)
	@echo "Built $^ into $(NPM_STAGE_DIR)"

build-js-metadata: build-native ## Refresh the tracked JS parameter metadata.
	@$(PYTHON_FOR_BUILD_CONFIG) scripts/generate_js_metadata.py --infomap-bin ./Infomap --output-dir $(JS_METADATA_DIR)
	@printf "Wrote JS metadata to %s\n" "$(JS_METADATA_DIR)"

test-js-metadata: build-native ## Regenerate JS metadata in a temp dir and verify tracked files are current.
	@tmpdir="$$(mktemp -d)"; \
	$(PYTHON_FOR_BUILD_CONFIG) scripts/generate_js_metadata.py --infomap-bin ./Infomap --output-dir "$$tmpdir"; \
	status=0; \
	diff -u "$(JS_PARAMETERS_JSON)" "$$tmpdir/parameters.json" || status=$$?; \
	rm -rf "$$tmpdir"; \
	exit $$status

$(JS_WORKER_OUTPUT_FORMATS): $(JS_OUTPUT_FORMATS_JSON) interfaces/js/scripts/write-worker-output-formats.mjs
	$(NPM) run build:worker-output-formats -- $@

# The three artifacts differ only in how they are linked, so they share the objects.
$(JS_OBJECT_DIR)/%.o: src/%.cpp $(MK_FILES) Makefile
	@mkdir -p $(dir $@)
	$(EMXX) $(EMXX_FLAGS) $(INFOMAP_VENDOR_CPPFLAGS) -MMD -MP -c $< -o $@

ifeq ($(filter clean clean-js,$(MAKECMDGOALS)),)
-include $(JS_OBJECTS:.o=.d)
endif

$(JS_WORKER_TARGET): $(JS_OBJECTS) $(PRE_WORKER_MODULES)
	@echo "Linking Infomap to run in a worker in the browser..."
	$(EMXX) $(EMXX_LINK_FLAGS) -s ENVIRONMENT=worker $(foreach file,$(PRE_WORKER_MODULES),--pre-js $(file)) -o $@ $(JS_OBJECTS)

test-js: build-js build-native ## Run JS lint/typecheck/unit/browser/package verification for the built npm package.
	$(RM) -r $(NPM_UNPACK_DIR) $(NPM_STAGE_DIR)/*.tgz $(NPM_PACK_JSON)
	@mkdir -p dist/npm
	$(NPM) run lint
	$(NPM) run format:check
	$(NPM) run typecheck
	$(NPM) run test:unit
	$(NPM) pack --json $(NPM_STAGE_DIR) > $(NPM_PACK_JSON)
	@pack_json="$(NPM_PACK_JSON)"; \
	pkg="$$(node --input-type=module -e "import fs from 'node:fs'; const [entry] = JSON.parse(fs.readFileSync(process.argv[1], 'utf8')); console.log(entry.filename);" "$$pack_json")"; \
	mv "$$pkg" dist/npm/; \
	mkdir -p $(NPM_UNPACK_DIR); \
	tar -xzf dist/npm/"$$pkg" -C $(NPM_UNPACK_DIR)
	$(NPM) run test:package
	$(NPM) run test:browser

build-node: $(JS_NODE_TARGET) $(JS_CLI_TARGET) ## Build the Emscripten Node module (CLI + programmatic) into build/js/.
	@echo "Built $(JS_NODE_TARGET) (library, MEMFS) and $(JS_CLI_TARGET) (bin, NODERAWFS)"

# Library artifact: MEMFS keeps everything in memory, so src/node.ts can write a
# network, run, and read results back without touching disk, and Infomap's output
# stays capturable (quiet by default). FS is exported for that staging.
$(JS_NODE_TARGET): $(JS_OBJECTS) $(PRE_NODE_MODULE)
	@echo "Linking the Infomap Node library (MEMFS)..."
	$(EMXX) $(EMXX_NODE_LINK_FLAGS) -s EXPORTED_RUNTIME_METHODS=callMain,FS --pre-js $(PRE_NODE_MODULE) -o $@ $(JS_OBJECTS)

# Bin artifact: NODERAWFS maps the filesystem to the real one, so the `infomap`
# command reads and writes files exactly like the native binary on any path.
$(JS_CLI_TARGET): $(JS_OBJECTS)
	@echo "Linking the Infomap Node CLI (NODERAWFS)..."
	$(EMXX) $(EMXX_NODE_LINK_FLAGS) -s NODERAWFS=1 -s EXPORTED_RUNTIME_METHODS=callMain -o $@ $(JS_OBJECTS)

test-node: build-node ## Build the Node module and smoke-test its CLI and programmatic API.
	$(NODE) $(JS_NODE_TEST)

clean-js: ## Remove JS build and pack outputs.
	$(RM) -r build/js dist/npm

format-js: ## Rewrite JS/TS sources with Biome.
	$(NPM) run format
