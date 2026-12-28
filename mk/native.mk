##@ C++

NATIVE_BINARY := Infomap
shell_quote = '$(subst ','\'',$(1))'
# One directory for each configuration. The checksum tells apart those that differ in
# CXX, CPPFLAGS or CXXFLAGS alone.
NATIVE_FLAGS_KEY := $(firstword $(shell printf '%s' $(call shell_quote,$(CXX) $(NATIVE_CXXFLAGS)) | cksum))
NATIVE_OBJECT_DIR := build/native/$(MODE)-omp$(OPENMP)-arch$(NATIVE_ARCH)-features-$(FEATURE_CACHE_KEY)-$(NATIVE_FLAGS_KEY)
LIB_OUTPUT := lib/libInfomap.a
PUBLIC_INCLUDE_DIR := include

NATIVE_OBJECTS := $(SOURCES:src/%.cpp=$(NATIVE_OBJECT_DIR)/%.o)
# The library has the objects of the binary, except that AS_LIB turns main.cpp's
# main() into functions to call.
LIB_MAIN_OBJECT := $(NATIVE_OBJECT_DIR)/main-lib.o
LIB_OBJECTS := $(filter-out $(NATIVE_OBJECT_DIR)/main.o,$(NATIVE_OBJECTS)) $(LIB_MAIN_OBJECT)
# Infomap's headers include {fmt}, so it goes along with them.
VENDORED_HEADERS := $(wildcard vendor/fmt/include/fmt/*.h)
LIB_HEADERS := $(HEADERS:src/%.h=$(PUBLIC_INCLUDE_DIR)/%.h) \
	$(VENDORED_HEADERS:vendor/fmt/include/%.h=$(PUBLIC_INCLUDE_DIR)/%.h)

# On clang/gnu, let the compiler emit a per-object .d file recording the headers
# each translation unit actually includes (-MMD), with phony targets for headers
# so a deleted/renamed header doesn't break the build (-MP). These deps replace
# the blanket "every object depends on every header" prerequisite below, so an
# edit to one header only rebuilds the TUs that include it. Other toolchains
# (e.g. MSVC) keep the conservative $(HEADERS) prerequisite via NATIVE_HEADER_DEP.
NATIVE_DEP_TRACKING := $(filter clang gnu,$(BUILD_CONFIG_COMPILER_FAMILY))
DEP_FLAGS = $(if $(NATIVE_DEP_TRACKING),-MMD -MP -MF $(@:.o=.d))
NATIVE_HEADER_DEP := $(if $(NATIVE_DEP_TRACKING),,$(HEADERS))
NATIVE_DEPS := $(sort $(NATIVE_OBJECTS:.o=.d) $(LIB_OBJECTS:.o=.d))

.PHONY: FORCE build-native build-lib test-cpp-examples clean-native format-native format-native-check

build-native: $(NATIVE_BINARY) ## Build the Infomap binary (MODE=release|debug, OPENMP=0|1).
	@printf "Built %s (MODE=%s OPENMP=%s FEATURES=%s)\n" "$(NATIVE_BINARY)" "$(MODE)" "$(OPENMP)" "$(if $(BUILD_CONFIG_ENABLED_FEATURES),$(BUILD_CONFIG_ENABLED_FEATURES),none)"

# Every configuration writes the same Infomap and lib/, so their times do not tell
# whether they are of this one. LINKED_WITH and ARCHIVED_WITH hold what they were made
# with, and they are made again when that is something else.
LINKED_WITH := build/native/linked-with
ARCHIVED_WITH := build/native/archived-with
LINK_CONFIG := $(strip $(NATIVE_OBJECT_DIR) $(CXX) $(NATIVE_LDFLAGS))
ARCHIVE_CONFIG := $(NATIVE_OBJECT_DIR)

ifneq ($(shell cat $(LINKED_WITH) 2>/dev/null),$(LINK_CONFIG))
$(NATIVE_BINARY): FORCE
endif
$(NATIVE_BINARY): $(NATIVE_OBJECTS)
	@echo "Linking object files to target $@..."
	$(CXX) $(NATIVE_LDFLAGS) -o $@ $(NATIVE_OBJECTS)
	@printf '%s\n' $(call shell_quote,$(LINK_CONFIG)) > $(LINKED_WITH)
	@echo "-- Link finished --"

# Vendored include paths go before NATIVE_CXXFLAGS, as in the CMake and setuptools
# builds: on macOS NATIVE_CXXFLAGS carries -I<brew prefix>/include, where a Homebrew
# fmt would otherwise shadow vendor/fmt.
COMPILE_NATIVE = $(CXX_COMPILE) $(INFOMAP_VENDOR_CPPFLAGS) $(NATIVE_CXXFLAGS) $(DEP_FLAGS)

$(NATIVE_OBJECT_DIR)/%.o: src/%.cpp $(NATIVE_HEADER_DEP) $(MK_FILES) Makefile
	@mkdir -p $(dir $@)
	$(COMPILE_NATIVE) -c $< -o $@

$(LIB_MAIN_OBJECT): src/main.cpp $(NATIVE_HEADER_DEP) $(MK_FILES) Makefile
	@mkdir -p $(dir $@)
	$(COMPILE_NATIVE) -DAS_LIB -c $< -o $@

build-lib: $(LIB_OUTPUT) $(LIB_HEADERS) ## Build the static C++ library and exported headers.
	@echo "Wrote static library to lib/ and headers to include/"

ifneq ($(shell cat $(ARCHIVED_WITH) 2>/dev/null),$(ARCHIVE_CONFIG))
$(LIB_OUTPUT): FORCE
endif

# Archive only the objects ($^ also lists the makefiles), and start from an
# empty archive: `ar r` updates in place, so members of deleted sources linger.
$(LIB_OUTPUT): $(LIB_OBJECTS) $(MK_FILES) Makefile
	@echo "Creating static library..."
	@mkdir -p $(dir $@)
	@$(RM) $@
	$(AR) rcs $@ $(LIB_OBJECTS)
	@echo $(ARCHIVE_CONFIG) > $(ARCHIVED_WITH)

$(PUBLIC_INCLUDE_DIR)/%.h: src/%.h
	@mkdir -p $(dir $@)
	@cp -a $^ $@

$(PUBLIC_INCLUDE_DIR)/fmt/%.h: vendor/fmt/include/fmt/%.h
	@mkdir -p $(dir $@)
	@cp -a $^ $@

# Compile examples/cpp/minimal against lib/ and include/ alone and run each program.
test-cpp-examples: build-lib ## Build the C++ examples against the static library and run them.
	@$(MAKE) --no-print-directory -C examples/cpp/minimal test CXX="$(CXX)" LDFLAGS="$(NATIVE_LDFLAGS)"

format-native: ## Rewrite C++ sources with clang-format.
	$(CLANG_FORMAT) -i $(HEADERS) $(SOURCES)

format-native-check: ## Verify C++ sources are clang-format clean.
	$(CLANG_FORMAT) --dry-run --Werror $(HEADERS) $(SOURCES)

clean-native: ## Remove native build artifacts, libraries, and CMake build dirs.
	$(RM) -r $(NATIVE_BINARY) build/native build/cmake* build/bench-correctness build/coverage \
		$(BUILD_CONFIG_MK) compile_commands.json lib include

# Pull in the auto-generated per-translation-unit header dependencies (no-op on
# a fresh tree; populated after the first compile). Guarded so `clean` targets
# don't regenerate them.
ifeq ($(filter clean clean-native,$(MAKECMDGOALS)),)
-include $(NATIVE_DEPS)
endif
