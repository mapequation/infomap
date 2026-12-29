# Tests of the default search that hold for --columnar too. They run again with it and with
# --columnar-classic, as <target>_columnar and <target>_columnar-classic: INFOMAP_TEST_ENGINE makes the
# test files add the flag (TestUtils.h).
function(add_infomap_columnar_contract_test target_name source_file)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${source_file}" source)
    set(filters "")
    foreach(name IN LISTS ARGN)
        # A test that is renamed or removed would no longer run here, without a word
        string(FIND "${source}" "TEST_CASE(\"${name} [" position)
        if(position EQUAL -1)
            message(FATAL_ERROR "No test in ${source_file} is called: ${name}")
        endif()
        # A comma separates the filters of doctest
        string(REPLACE "," "?" name "${name}")
        list(APPEND filters "${name} ?fast?*")
    endforeach()
    list(JOIN filters "," filters)

    foreach(engine IN ITEMS columnar columnar-classic)
        # In a folder of its own, as the test without the engine writes files with the same names
        set(folder "${CMAKE_CURRENT_BINARY_DIR}/${engine}-contract")
        file(MAKE_DIRECTORY "${folder}")
        add_test(
            NAME ${target_name}_${engine}
            COMMAND ${target_name} "--test-case=${filters}"
            WORKING_DIRECTORY "${folder}"
        )
        set_tests_properties(
            ${target_name}_${engine}
            PROPERTIES
                ENVIRONMENT "INFOMAP_TEST_ENGINE=${engine}"
                LABELS "fast;core;columnar"
        )
    endforeach()
endfunction()

add_infomap_columnar_contract_test(infomap_cpp_lifecycle_tests test/cpp/test_infomap_wrapper.cpp
    "Run throws InterruptionError when the handler requests cancellation"
    "The in-optimizer cancellation checkpoint is reached during a run"
    "A non-cancelling handler produces the same result as a no-handler run"
    "requestInterrupt() aborts the run even when the handler returns false"
    "An interrupted instance recovers to a sane, deterministic result"
    "Infomap partitions the unweighted two-triangle fixture into two modules"
    "Infomap can rerun the same multi-trial instance safely"
    "Converge is deterministic for a given input and seed"
    "Run reports write machine-readable JSON with no-file-output"
    "Parallel trials are deterministic for the same seed"
    "Parallel trials are invariant to worker count"
    "Parallel trials with one trial warn and run serially"
    "Parallel trials run with variable Markov time without falling back"
    "Parallel trials run with entropy correction without falling back"
    "Serial entropy correction is deterministic across fresh instances"
    "Parallel trials with variable Markov time are invariant to worker count"
    "Parallel trials with entropy correction are invariant to worker count"
    "Infomap reruns ninetriangles deterministically on the same instance"
    "readInputData accumulate=false replaces the previous network"
    "readInputData accumulate=true appends first-order fixtures"
    "readInputData accumulate mode stays stable across multiple runs on the same instance"
    "Higher-order module queries require state ids"
    "Higher-order input reruns deterministically on the same instance"
    "File-backed multilayer input clusters as a higher-order network"
    "writeTree and writeClu render higher-order state output"
    "OutputView projects first-order leaf rows"
    "OutputView separates higher-order physical and state rows"
    "OutputView exposes multilayer state layer ids"
    "OutputView applies bipartite hide filter centrally"
    "writeFlowTree is stable across repeated calls on the same instance"
    "writeResult renders selected first-order output artifacts"
    "writeResult renders selected physical and state output artifacts"
)

add_infomap_columnar_contract_test(infomap_cpp_partition_tests test/cpp/test_partition.cpp
    "Cluster-data clu fixture initializes a two-level partition"
    "Tree cluster-data fixture initializes a multi-level tree"
    "Tree cluster-data reinit and rerun stay stable on the same instance"
    "Soft cluster-data can be optimized away when it is suboptimal"
    "Hard cluster-data preserves the imposed coarse partition"
    "Embedded JSON path seeds the initial partition"
    "Hard cluster-data reinit and rerun stay stable on the same instance"
    "Hard cluster-data rerun preserves leaf metadata on the same instance"
    "Tree round-trip reproduces codelength on a regular network"
    "Tree round-trip reproduces codelength on a higher-order (states) network"
    "Tree round-trip reproduces codelength on a multilayer network"
    "Tree cluster-data tolerates repeated reinit on the same higher-order instance"
    "No-infomap tree cluster-data reruns preserve loaded codelength"
    "numNonTrivialTopModules is zero when all nodes are in one module"
    "A meta-data search ending at singleton modules falls back to one module (#1320)"
)

add_infomap_columnar_contract_test(infomap_cpp_flow_tests test/cpp/test_flow.cpp
    "Recorded teleportation stays stable across trial counts for the directed fixture"
    "Directed to-nodes teleportation keeps the expected coarse partition"
    "Regularized multilayer flow supports non-dense matchable state ids"
    "Regularized multilayer ego flow matches analytic prior-strength sample"
    "Regularized multilayer asymmetric flow matches analytic prior-strength sample"
    "Regularized multilayer matchable state-id flow matches analytic prior-strength sample"
    "Directed regularized codelength matches analytic multi-level tree"
    "Precomputed flow fixture remains runnable in C++ tests"
    "multilayer-relax-to-self reproduces spread's codelength bit-exactly"
    "multilayer-relax-to-self matches spread on a single-node overlap"
    "A link-free network keeps its trivial answer when the walk does not need to move"
    "Variable Markov time scales each node's links by its own flow when a node has no out-links"
)

add_infomap_columnar_contract_test(infomap_cpp_lossy_tests test/cpp/test_lossy.cpp
    "Lossy: rejects unsupported input detected after parsing"
    "Lossy: paper benchmark partition gives the published code lengths at lambda 2"
    "Lossy: direct optimization at lambda 2 finds cliques standard and chain as one noise module"
    "Lossy: lambda -> 0 lumps everything into one noise module"
    "Lossy: reported codelength equals rate plus lambda times distortion"
    "Lossy: rerun on the same instance preserves partition and codelength"
    "Lossy: tree output header reports lambda, rate and distortion"
    "Lossy: reciprocal link listing gives identical results to single listing"
    "Lossy: reported one-level reference is the lambda-independent lossless L1"
    "Lossy: noiseTopModules reports which top modules are noise"
)

# Tests of --columnar that hold for --columnar-classic too
foreach(target_name IN ITEMS infomap_cpp_columnar_partition_tests infomap_cpp_columnar_flow_tests infomap_cpp_columnar_lifecycle_tests)
    set(folder "${CMAKE_CURRENT_BINARY_DIR}/columnar-classic-contract")
    add_test(NAME ${target_name}_classic COMMAND ${target_name} WORKING_DIRECTORY "${folder}")
    set_tests_properties(
        ${target_name}_classic
        PROPERTIES
            ENVIRONMENT "INFOMAP_TEST_CLASSIC_COLUMNAR=1"
            LABELS "fast;core;columnar"
    )
endforeach()
