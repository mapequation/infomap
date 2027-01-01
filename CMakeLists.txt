cmake_minimum_required(VERSION 3.21)
project(infomap LANGUAGES CXX)

# Every target but one test builds as C++14 (see CXX_STANDARD in scripts/build_config.py).
# Without this, a target whose compiler defaults to a newer standard gets no -std flag.
set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Clang and GCC accept some C++17 syntax in C++14 mode with only a warning. infomap_core
# gets the error from the build policy; this gives it to the CLI, tests and benchmark too.
# GCC only has the flag from 12 on, and clang-cl takes MSVC-style options instead.
if((CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
   OR (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 12))
    add_compile_options(-Werror=c++17-extensions)
endif()

option(INFOMAP_USE_OPENMP "Enable OpenMP support when available." ON)
option(INFOMAP_ENABLE_SANITIZERS "Enable address and undefined behavior sanitizers." OFF)
option(INFOMAP_ENABLE_TSAN "Enable the thread sanitizer (Clang only; excludes INFOMAP_ENABLE_SANITIZERS)." OFF)
option(INFOMAP_FP_TRAPS "Trap invalid operations and division by zero in the C++ test runner." OFF)
option(INFOMAP_BUILD_FUZZERS "Build libFuzzer harnesses for the network intake and full runs (Clang only)." OFF)
option(INFOMAP_ENABLE_COVERAGE "Instrument for Clang source-based coverage (llvm-cov). Run via make coverage." OFF)
option(INFOMAP_CHECK_INVARIANTS "Compile in the flow invariant checks (SearchInvariants.h). Always on with sanitizers, fuzzers or INFOMAP_MODE=debug." OFF)
option(INFOMAP_FAULT_INJECTION "Compile in the test-only fault injection hooks (utils/FaultInjection.h). Always on with sanitizers, TSan or INFOMAP_MODE=debug." OFF)
option(INFOMAP_NATIVE_ARCH "Enable -march=native, LTO, and loop unrolling for the host CPU. Produces non-portable binaries; opt-in for local builds only." OFF)
set(INFOMAP_MODE "release" CACHE STRING "Build mode shared with the Make-based native build policy.")
set_property(CACHE INFOMAP_MODE PROPERTY STRINGS release debug)
set(INFOMAP_EXTRA_CPPFLAGS "" CACHE STRING "Extra preprocessor/compiler flags appended to the shared build policy.")
set(INFOMAP_EXTRA_CXX_FLAGS "" CACHE STRING "Extra C++ compiler flags appended to the shared build policy.")
set(INFOMAP_EXTRA_LINK_FLAGS "" CACHE STRING "Extra linker flags appended to the shared build policy.")
set(INFOMAP_FEATURES "" CACHE STRING "Space- or comma-separated experimental feature names to compile in. Empty builds the default stable feature set.")

# Keep CMake build types available for generators and output directories, but let the
# shared build policy own optimization, debug, and OpenMP flags across all surfaces.
set(CMAKE_CXX_FLAGS_DEBUG "" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_MINSIZEREL "" CACHE STRING "" FORCE)

include(CTest)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

if(INFOMAP_USE_OPENMP)
    set(INFOMAP_OPENMP_ARG 1)
else()
    set(INFOMAP_OPENMP_ARG 0)
endif()

if(INFOMAP_NATIVE_ARCH)
    set(INFOMAP_NATIVE_ARCH_ARG 1)
else()
    set(INFOMAP_NATIVE_ARCH_ARG 0)
endif()

execute_process(
    COMMAND
        "${CMAKE_COMMAND}" -E env
        "CPPFLAGS=${INFOMAP_EXTRA_CPPFLAGS}"
        "CXXFLAGS=${INFOMAP_EXTRA_CXX_FLAGS}"
        "LDFLAGS=${INFOMAP_EXTRA_LINK_FLAGS}"
        "MACOSX_DEPLOYMENT_TARGET=$ENV{MACOSX_DEPLOYMENT_TARGET}"
        "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_config.py" json
        --mode "${INFOMAP_MODE}"
        --openmp "${INFOMAP_OPENMP_ARG}"
        --native-arch "${INFOMAP_NATIVE_ARCH_ARG}"
        --features "${INFOMAP_FEATURES}"
        --compiler "${CMAKE_CXX_COMPILER}"
        --platform "${CMAKE_SYSTEM_NAME}"
    OUTPUT_VARIABLE INFOMAP_BUILD_CONFIG_JSON
    ERROR_VARIABLE INFOMAP_BUILD_CONFIG_ERROR
    RESULT_VARIABLE INFOMAP_BUILD_CONFIG_RESULT
    OUTPUT_STRIP_TRAILING_WHITESPACE
)

if(NOT INFOMAP_BUILD_CONFIG_RESULT EQUAL 0)
    message(FATAL_ERROR "Failed to resolve Infomap build config: ${INFOMAP_BUILD_CONFIG_ERROR}")
endif()

function(infomap_json_array output_name field_name)
    string(JSON ITEM_COUNT LENGTH "${INFOMAP_BUILD_CONFIG_JSON}" "${field_name}")
    set(ITEMS "")
    if(ITEM_COUNT GREATER 0)
        math(EXPR ITEM_LAST "${ITEM_COUNT} - 1")
        foreach(INDEX RANGE ${ITEM_LAST})
            string(JSON ITEM GET "${INFOMAP_BUILD_CONFIG_JSON}" "${field_name}" ${INDEX})
            list(APPEND ITEMS "${ITEM}")
        endforeach()
    endif()
    set(${output_name} "${ITEMS}" PARENT_SCOPE)
endfunction()

infomap_json_array(INFOMAP_COMPILE_FLAGS cmake_compile_flags)
infomap_json_array(INFOMAP_OPENMP_COMPILE_FLAGS cmake_openmp_compile_flags)
infomap_json_array(INFOMAP_LINK_FLAGS link_flags)
infomap_json_array(INFOMAP_ENABLED_FEATURE_DEFINES enabled_feature_defines)

# The make targets always define the launcher, empty with USE_CCACHE=0.
if(NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
    find_program(CCACHE ccache)
    if(CCACHE)
        set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE}")
    endif()
endif()
message(STATUS "C++ compiler launcher: ${CMAKE_CXX_COMPILER_LAUNCHER}")

# GCC + LTO: plain `ar`/`ranlib` strip the LTO bitcode from object files,
# leaving an empty/broken static archive. Prefer the LTO-aware wrappers
# (gcc-ar/gcc-ranlib) when both are in play. clang's archiver handles LTO
# bitcode natively, so no override is needed there. Mirror of the mk/common.mk
# detection so the CMake build path is consistent with the Makefile build path.
if(INFOMAP_NATIVE_ARCH AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    find_program(INFOMAP_GCC_AR gcc-ar)
    find_program(INFOMAP_GCC_RANLIB gcc-ranlib)
    if(INFOMAP_GCC_AR AND INFOMAP_GCC_RANLIB)
        set(CMAKE_AR "${INFOMAP_GCC_AR}")
        set(CMAKE_RANLIB "${INFOMAP_GCC_RANLIB}")
        message(STATUS "INFOMAP_NATIVE_ARCH: using ${INFOMAP_GCC_AR} / ${INFOMAP_GCC_RANLIB} for LTO-safe static archives")
    else()
        message(WARNING "INFOMAP_NATIVE_ARCH=ON with GCC but gcc-ar / gcc-ranlib not found in PATH. The static infomap_core archive may end up empty under -flto.")
    endif()
endif()

file(GLOB_RECURSE infomap_headers CONFIGURE_DEPENDS "src/*.h")
file(GLOB_RECURSE infomap_sources CONFIGURE_DEPENDS "src/*.cpp")
set(infomap_main_source "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")
list(REMOVE_ITEM infomap_sources "${infomap_main_source}")

add_library(infomap_core ${infomap_headers} ${infomap_sources})
target_include_directories(infomap_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(infomap_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/vendor/nlohmann_json/include")
# fmt is included from headers under src/ (utils/format.h), so it must be PUBLIC
# to propagate to the CLI, benchmark, and cpp-test targets that consume src/.
target_include_directories(infomap_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/vendor/fmt/include")
target_compile_features(infomap_core PUBLIC cxx_std_14)
set_target_properties(infomap_core PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(infomap_core PRIVATE ${INFOMAP_COMPILE_FLAGS})
# OpenMP is PUBLIC while the rest of the policy stays PRIVATE, because it changes what
# the sources *mean* rather than how well they are compiled: src/ and test/ both branch
# on _OPENMP, so a consumer compiled without the flag silently drops those branches
# while still linking libomp -- which is how every #ifdef _OPENMP test case in the
# suite came to compile to nothing (#930).
target_compile_options(infomap_core PUBLIC ${INFOMAP_OPENMP_COMPILE_FLAGS})
# /utf-8 is PUBLIC for the same reason: utils/Log.h includes {fmt}, which fails a
# static_assert on MSVC without it, so every translation unit that includes
# Infomap's headers needs the flag, not only the sources compiled here.
if("/utf-8" IN_LIST INFOMAP_COMPILE_FLAGS)
    target_compile_options(infomap_core PUBLIC /utf-8)
endif()
target_compile_definitions(infomap_core PUBLIC ${INFOMAP_ENABLED_FEATURE_DEFINES})
# PUBLIC: InfomapBase.h declares checkInvariants differently with and without it, so every
# consumer of the headers has to see the same value. Never set for release builds.
if(INFOMAP_CHECK_INVARIANTS OR INFOMAP_ENABLE_SANITIZERS OR INFOMAP_BUILD_FUZZERS OR INFOMAP_MODE STREQUAL "debug")
    target_compile_definitions(infomap_core PUBLIC INFOMAP_CHECK_INVARIANTS=1)
endif()
# PUBLIC so the tests that arm the hooks see the same value as the core. Never set for
# release builds or the benchmarks.
if(INFOMAP_FAULT_INJECTION OR INFOMAP_ENABLE_SANITIZERS OR INFOMAP_ENABLE_TSAN OR INFOMAP_MODE STREQUAL "debug")
    target_compile_definitions(infomap_core PUBLIC INFOMAP_FAULT_INJECTION=1)
endif()
target_link_options(infomap_core PUBLIC ${INFOMAP_LINK_FLAGS})

if(INFOMAP_ENABLE_SANITIZERS)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        # -fno-sanitize-recover=undefined: without it UBSan prints "runtime
        # error: ..." and carries on, so the doctest binary exits 0, ctest
        # reports Passed, and --output-on-failure never shows the diagnostic --
        # the blocking sanitizer job could not fail on any UB finding.
        # float-divide-by-zero is not in the undefined group, but a division by
        # zero is how a wrong codelength usually starts (#1171).
        target_compile_options(infomap_core PUBLIC -fsanitize=address,undefined,float-divide-by-zero -fno-sanitize-recover=undefined,float-divide-by-zero -fno-omit-frame-pointer)
        target_link_options(infomap_core PUBLIC -fsanitize=address,undefined,float-divide-by-zero)
    else()
        message(FATAL_ERROR "INFOMAP_ENABLE_SANITIZERS requires Clang or GCC.")
    endif()
endif()

if(INFOMAP_ENABLE_TSAN)
    if(INFOMAP_ENABLE_SANITIZERS)
        message(FATAL_ERROR "INFOMAP_ENABLE_TSAN cannot be combined with INFOMAP_ENABLE_SANITIZERS.")
    endif()
    # The fuzz build adds AddressSanitizer to the core on its own.
    if(INFOMAP_BUILD_FUZZERS)
        message(FATAL_ERROR "INFOMAP_ENABLE_TSAN cannot be combined with INFOMAP_BUILD_FUZZERS.")
    endif()
    # Clang only: TSan needs the OpenMP runtime to report its synchronisation,
    # which LLVM's libomp does through Archer (OMP_TOOL_LIBRARIES). GCC's
    # libgomp has no OMPT support for Archer to attach to, so every barrier
    # would read as a race.
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "INFOMAP_ENABLE_TSAN requires Clang.")
    endif()
    target_compile_options(infomap_core PUBLIC -fsanitize=thread -fno-omit-frame-pointer)
    target_link_options(infomap_core PUBLIC -fsanitize=thread)
endif()

if(INFOMAP_FP_TRAPS AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # Clang assumes floating-point operations never trap, so the optimizer
    # computes a division ahead of the branch that discards it. With the traps
    # on that is a false hit. GCC defaults to -ftrapping-math.
    target_compile_options(infomap_core PUBLIC -ffp-exception-behavior=maytrap)
endif()

if(INFOMAP_ENABLE_COVERAGE)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "INFOMAP_ENABLE_COVERAGE requires Clang.")
    endif()
    target_compile_options(infomap_core PUBLIC -fprofile-instr-generate -fcoverage-mapping)
    target_link_options(infomap_core PUBLIC -fprofile-instr-generate)
endif()

add_executable(infomap_cli "${infomap_main_source}")
target_link_libraries(infomap_cli PRIVATE infomap_core)
# Without these, the linker can keep a copy of an inline function that is not optimized.
target_compile_options(infomap_cli PRIVATE ${INFOMAP_COMPILE_FLAGS})
set_target_properties(infomap_cli PROPERTIES OUTPUT_NAME "Infomap")

if(BUILD_TESTING)
    add_executable(
        infomap_native_benchmark
        test/bench/native_benchmark.cpp
    )
    target_include_directories(
        infomap_native_benchmark
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${CMAKE_CURRENT_SOURCE_DIR}/test"
            "${CMAKE_CURRENT_SOURCE_DIR}/vendor/nlohmann_json/include"
    )
    target_link_libraries(infomap_native_benchmark PRIVATE infomap_core)
    target_compile_options(infomap_native_benchmark PRIVATE ${INFOMAP_COMPILE_FLAGS})

    # All that ctest runs. add_infomap_cpp_test() adds each test to it.
    add_custom_target(infomap_cpp_tests DEPENDS infomap_cli)

    function(add_infomap_cpp_test target_name source_file labels)
        add_executable(
            ${target_name}
            test/cpp/doctest_main.cpp
            ${source_file}
        )
        target_include_directories(
            ${target_name}
            PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/src"
                "${CMAKE_CURRENT_SOURCE_DIR}/test/cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/vendor/nlohmann_json/include"
        )
        target_compile_definitions(
            ${target_name}
            PRIVATE
                INFOMAP_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
        )
        # Lets a test assert that the OpenMP flags actually reached this translation
        # unit. Derived from the emitted flags rather than INFOMAP_USE_OPENMP, so a
        # toolchain for which the policy emits nothing does not expect _OPENMP.
        if(INFOMAP_OPENMP_COMPILE_FLAGS)
            target_compile_definitions(${target_name} PRIVATE INFOMAP_TEST_EXPECT_OPENMP=1)
        endif()
        if(INFOMAP_FP_TRAPS)
            target_compile_definitions(${target_name} PRIVATE INFOMAP_TEST_FP_TRAPS=1)
        endif()
        target_link_libraries(${target_name} PRIVATE infomap_core)
        add_dependencies(infomap_cpp_tests ${target_name})
        set_property(GLOBAL APPEND PROPERTY INFOMAP_CPP_TEST_FILES "${source_file}")
        add_test(NAME ${target_name} COMMAND ${target_name})
        set_tests_properties(${target_name} PROPERTIES LABELS "${labels}")
    endfunction()

    add_infomap_cpp_test(infomap_cpp_network_tests test/cpp/test_network.cpp "fast;core;network;parser")
    add_infomap_cpp_test(infomap_cpp_lifecycle_tests test/cpp/test_infomap_wrapper.cpp "fast;core;lifecycle;crash")
    add_infomap_cpp_test(infomap_cpp_partition_tests test/cpp/test_partition.cpp "fast;core;partition;parser")
    add_infomap_cpp_test(infomap_cpp_super_module_merge_tests test/cpp/test_super_module_merge.cpp "fast;core;partition")
    add_infomap_cpp_test(infomap_cpp_flow_tests test/cpp/test_flow.cpp "fast;core;flow")
    add_infomap_cpp_test(infomap_cpp_utils_io_tests test/cpp/test_utils_io.cpp "fast;core;utils;io")
    add_infomap_cpp_test(infomap_cpp_program_interface_tests test/cpp/test_program_interface.cpp "fast;core;parser;cli")
    add_infomap_cpp_test(infomap_cpp_config_tests test/cpp/test_config.cpp "fast;core;config;cli")
    add_infomap_cpp_test(infomap_cpp_thread_config_tests test/cpp/test_thread_config.cpp "fast;core;threads")
    add_infomap_cpp_test(infomap_cpp_no_output_tests test/cpp/test_no_output.cpp "fast;core;output;library")
    add_infomap_cpp_test(infomap_cpp_trial_results_tests test/cpp/test_trial_results.cpp "fast;core;merge")
    add_infomap_cpp_test(infomap_cpp_output_view_tests test/cpp/test_output_view.cpp "fast;core;output")
    add_infomap_cpp_test(infomap_cpp_object_pool_tests test/cpp/test_object_pool.cpp "fast;core;memory")
    # Replaces operator new. Not with the containers of MSVC, whose debug form takes memory in moves
    # and default constructors that are noexcept. TSan has an operator new of its own, which cannot
    # be replaced, and the test has only one thread.
    if(MSVC OR INFOMAP_ENABLE_TSAN)
        set_property(GLOBAL APPEND PROPERTY INFOMAP_CPP_TEST_FILES test/cpp/test_out_of_memory.cpp)
    else()
        add_infomap_cpp_test(infomap_cpp_out_of_memory_tests test/cpp/test_out_of_memory.cpp "fast;core;crash")
    endif()
    add_infomap_cpp_test(infomap_cpp_module_tree_tests test/cpp/test_module_tree.cpp "fast;core;memory")
    add_infomap_cpp_test(infomap_cpp_iterators_tests test/cpp/test_iterators.cpp "fast;core;memory")
    # Everything else builds as C++14. This holds our iterators to the concepts of C++20.
    if("cxx_std_20" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
        add_infomap_cpp_test(infomap_cpp_iterators_cpp20_tests test/cpp/test_iterators_cpp20.cpp "fast;core;memory")
        set_target_properties(infomap_cpp_iterators_cpp20_tests PROPERTIES CXX_STANDARD 20)
    endif()
    add_infomap_cpp_test(infomap_cpp_csr_links_tests test/cpp/test_csr_links.cpp "fast;core;memory")
    add_infomap_cpp_test(infomap_cpp_memory_teleportation_tests test/cpp/test_memory_teleportation.cpp "fast;core;flow")
    add_infomap_cpp_test(infomap_cpp_flow_correction_tests test/cpp/test_flow_correction.cpp "fast;core;flow")
    add_infomap_cpp_test(infomap_cpp_layer_links_tests test/cpp/test_layer_links.cpp "fast;core;multilayer")
    add_infomap_cpp_test(infomap_cpp_lossy_tests test/cpp/test_lossy.cpp "fast;core;lossy")
    add_infomap_cpp_test(infomap_cpp_meta_data_encoding_tests test/cpp/test_meta_data_encoding.cpp "fast;core;meta-data-encoding")
    add_infomap_cpp_test(infomap_cpp_bipartite_tests test/cpp/test_bipartite.cpp "fast;core;mapeq")
    add_infomap_cpp_test(infomap_cpp_preferred_levels_tests test/cpp/test_preferred_levels.cpp "fast;core;preferred-levels")
    add_infomap_cpp_test(infomap_cpp_flow_oracle_tests test/cpp/test_flow_oracle.cpp "fast;core;flow")
    add_infomap_cpp_test(infomap_cpp_random_tests test/cpp/test_random.cpp "fast;core;rng")
    add_infomap_cpp_test(infomap_cpp_map_equation_invariants_tests test/cpp/test_map_equation_invariants.cpp "fast;core;mapeq")
    add_infomap_cpp_test(infomap_cpp_search_oracle_tests test/cpp/test_search_oracle.cpp "fast;core;mapeq")
    add_infomap_cpp_test(infomap_cpp_infomath_tests test/cpp/test_infomath.cpp "fast;core;utils")
    add_infomap_cpp_test(infomap_cpp_non_redundant_tests test/cpp/test_non_redundant_columnar.cpp "fast;core;non-redundant")
    add_infomap_cpp_test(infomap_cpp_lhat_star_tests test/cpp/test_lhat_star_columnar.cpp "fast;core;non-redundant")
    add_infomap_cpp_test(infomap_cpp_columnar_stack_tests test/cpp/test_columnar_stack.cpp "fast;core;columnar-stack")
    add_infomap_cpp_test(infomap_cpp_columnar_mem_correction_tests test/cpp/test_columnar_mem_correction.cpp "fast;core;columnar-stack")
    add_infomap_cpp_test(infomap_cpp_columnar_grandparent_refine_tests test/cpp/test_columnar_grandparent_refine.cpp "fast;core;columnar-stack")
    add_infomap_cpp_test(infomap_cpp_columnar_partition_tests test/cpp/test_columnar_partition.cpp "fast;core;columnar")
    add_infomap_cpp_test(infomap_cpp_columnar_flow_tests test/cpp/test_columnar_flow.cpp "fast;core;columnar")
    add_infomap_cpp_test(infomap_cpp_columnar_teleport_sums_tests test/cpp/test_columnar_teleport_sums.cpp "fast;core;columnar")
    add_infomap_cpp_test(infomap_cpp_columnar_lifecycle_tests test/cpp/test_columnar_lifecycle.cpp "fast;core;columnar")
    add_infomap_cpp_test(infomap_cpp_columnar_reporting_tests test/cpp/test_columnar_reporting.cpp "fast;core;columnar")
    include(test/cpp/columnar_contract.cmake)

    # A test file that is not registered above would never run, without a word.
    file(GLOB infomap_cpp_test_files CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "test/cpp/test_*.cpp")
    get_property(infomap_registered_test_files GLOBAL PROPERTY INFOMAP_CPP_TEST_FILES)
    list(REMOVE_ITEM infomap_cpp_test_files ${infomap_registered_test_files})
    if(infomap_cpp_test_files)
        message(FATAL_ERROR "No add_infomap_cpp_test() for: ${infomap_cpp_test_files}")
    endif()

    # A test that runs a script in test/scripts on the CLI. The script gets the path
    # to the binary and any further arguments. Exit code 77 means skipped.
    function(add_infomap_script_test name script labels)
        add_test(
            NAME ${name}
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/scripts/${script}" "$<TARGET_FILE:infomap_cli>" ${ARGN}
        )
        set_tests_properties(${name} PROPERTIES LABELS "${labels}" SKIP_RETURN_CODE 77)
    endfunction()

    add_infomap_script_test(print_json_parameters check_print_json_parameters.py "fast;core;parser;cli")
    add_infomap_script_test(binding_defaults check_binding_defaults.py "fast;core;parser;cli")
    add_infomap_script_test(shell_completion check_shell_completion.py "fast;core;parser;cli")
    add_infomap_script_test(interrupted_artifact check_interrupted_artifact.py "core;cli;crash")
    add_infomap_script_test(shell_contract check_shell_contract.py "core;cli")
    add_infomap_script_test(help_contract check_help_contract.py "fast;core;parser;cli")
    add_infomap_script_test(pretty_output check_pretty_output.py "fast;core;output;cli" "${CMAKE_CURRENT_SOURCE_DIR}")
    add_infomap_script_test(run_metadata_cli check_run_metadata_cli.py "fast;core;output;cli")
    add_infomap_script_test(run_reports_cli check_run_reports_cli.py "fast;core;output;cli")
    add_infomap_script_test(trial_results_cli check_trial_results_cli.py "fast;core;merge;cli")

    add_test(
        NAME js_output_format_manifest
        COMMAND
            "${CMAKE_COMMAND}" -E env "CXX=${CMAKE_CXX_COMPILER}"
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test/scripts/check_js_output_formats.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/config/OutputFormats.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/interfaces/js/generated/output-formats.json"
    )
    set_tests_properties(js_output_format_manifest PROPERTIES LABELS "fast;core;output;js")

    # The OpenMP paths the unit tests barely reach (recursive partition tasks,
    # inner parallelization, parallel trials). Only meaningful under TSan.
    if(INFOMAP_ENABLE_TSAN)
        add_infomap_script_test(tsan_cli check_tsan_cli.py "core;cli;threads")
    endif()

    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(infomap_cpp_lifecycle_tests PRIVATE -fno-access-control)
        target_compile_options(infomap_cpp_partition_tests PRIVATE -fno-access-control)
        target_compile_options(infomap_cpp_bipartite_tests PRIVATE -fno-access-control)
        # Reaches the private search of an instance, to price its partition from
        # scratch and compare that with the tracked codelength.
        target_compile_options(infomap_cpp_map_equation_invariants_tests PRIVATE -fno-access-control)
        target_compile_options(infomap_cpp_search_oracle_tests PRIVATE -fno-access-control)
    endif()
endif()

# libFuzzer harnesses for the network intake and full runs. Opt-in and
# Clang-only; kept out of BUILD_TESTING / infomap_cpp_tests / ctest (not
# pass/fail unit tests). Run via `make fuzz` (FUZZ_TARGET=run for full runs,
# FUZZ_TARGET=cluster for cluster data).
# Configure with -DINFOMAP_BUILD_FUZZERS=ON -DINFOMAP_USE_OPENMP=OFF.
if(INFOMAP_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "INFOMAP_BUILD_FUZZERS requires Clang (libFuzzer).")
    endif()
    # Instrument the core for coverage-guided fuzzing plus the sanitizers the
    # harness links, so findings surface from library code, not just the harness.
    target_compile_options(infomap_core
        PRIVATE -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
    # PUBLIC link options so every consumer of the instrumented core (the CLI,
    # stray test targets) links the sanitizer runtimes too -- without this,
    # building anything but fuzz_intake in a fuzz-configured tree fails at
    # link with undefined ASAN symbols. Mirrors the INFOMAP_ENABLE_SANITIZERS
    # block above.
    target_link_options(infomap_core PUBLIC -fsanitize=address,undefined)

    # fuzz_intake: the parsers only. fuzz_run: a full run with fuzzer-chosen
    # options and the flow invariants on. fuzz_cluster: cluster data input
    # (--cluster-data) on small fixed networks.
    foreach(fuzz_target fuzz_intake fuzz_run fuzz_cluster)
        add_executable(${fuzz_target} test/fuzz/${fuzz_target}.cpp)
        target_link_libraries(${fuzz_target} PRIVATE infomap_core)
        target_compile_options(${fuzz_target}
            PRIVATE -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
        target_link_options(${fuzz_target} PRIVATE -fsanitize=fuzzer,address,undefined)
    endforeach()
    # Reaches the private calcCodelengthOnTree and normalizeTreePaths to check the
    # finished tree, as the invariant tests do.
    target_compile_options(fuzz_cluster PRIVATE -fno-access-control)
endif()
