# Prototype: the engine handle the R6 class talks to, backed by cpp11.
#
# The R6 class calls `private$.swig$method(...)`. To run the package's own
# tests against a cpp11 backend without touching the facade, this returns an
# environment with the same method names. A real switch would call the `im_*`
# functions from the R6 class directly and drop this file.

.optional <- function(args, index, is_type, convert) {
  for (value in args) {
    if (is_type(value)) return(convert(value))
  }
  NULL
}

InfomapWrapper <- function(cli = "") {
  ptr <- im_new(as.character(cli))

  network <- list2env(
    list(
      numNodes = function() im_net_num_nodes(ptr),
      numPhysicalNodes = function() im_net_num_physical_nodes(ptr),
      numLinks = function() im_net_num_links(ptr),
      haveMemoryInput = function() im_net_have_memory_input(ptr),
      haveStateNodeWeights = function() im_net_have_state_node_weights(ptr),
      bipartiteStartId = function() im_net_bipartite_start_id(ptr),
      writePajekNetwork = function(filename, flow = FALSE) {
        invisible(im_net_write_pajek_network(ptr, filename, flow))
      },
      writeStateNetwork = function(filename) {
        invisible(im_net_write_state_network(ptr, filename))
      }
    ),
    parent = emptyenv()
  )

  self <- list(
    readInputData = function(filename = "", accumulate = TRUE) {
      invisible(im_read_input_data(ptr, filename, accumulate))
    },
    run = function(parameters = "") invisible(im_run(ptr, parameters)),
    network = function() network,

    addNode = function(id, ...) {
      extra <- list(...)
      invisible(im_add_node(
        ptr,
        as.integer(id),
        .optional(extra, 1L, is.character, as.character),
        .optional(extra, 1L, is.numeric, as.numeric)
      ))
    },
    addNodes = function(ids, ...) {
      extra <- list(...)
      invisible(im_add_nodes(
        ptr,
        ids,
        .optional(extra, 1L, is.character, as.character),
        .optional(extra, 1L, is.numeric, as.numeric)
      ))
    },
    addName = function(id, name) invisible(im_add_name(ptr, as.integer(id), name)),
    addNames = function(ids, names) invisible(im_add_names(ptr, ids, names)),
    addStateNode = function(id, phys_id, ...) {
      extra <- list(...)
      invisible(im_add_state_node(
        ptr,
        as.integer(id),
        as.integer(phys_id),
        .optional(extra, 1L, is.character, as.character),
        .optional(extra, 1L, is.numeric, as.numeric)
      ))
    },
    addStateNodes = function(ids, phys_ids, ...) {
      extra <- list(...)
      invisible(im_add_state_nodes(
        ptr,
        ids,
        phys_ids,
        .optional(extra, 1L, is.character, as.character),
        .optional(extra, 1L, is.numeric, as.numeric)
      ))
    },
    addLinks = function(sources, targets, weights) {
      invisible(im_add_links(ptr, sources, targets, weights))
    },
    removeLink = function(source, target) im_remove_link(ptr, source, target),
    addMetaData = function(node_id, meta) invisible(im_add_meta_data(ptr, node_id, meta)),
    addMultilayerLink = function(layer1, n1, layer2, n2, weight = 1) {
      invisible(im_add_multilayer_link(ptr, layer1, n1, layer2, n2, as.numeric(weight)))
    },
    addMultilayerLinks = function(layers1, nodes1, layers2, nodes2, weights) {
      invisible(im_add_multilayer_links(ptr, layers1, nodes1, layers2, nodes2, weights))
    },
    addMultilayerIntraLink = function(layer, n1, n2, weight) {
      invisible(im_add_multilayer_intra_link(ptr, layer, n1, n2, as.numeric(weight)))
    },
    addMultilayerIntraLinks = function(layers, sources, targets, weights) {
      invisible(im_add_multilayer_intra_links(ptr, layers, sources, targets, weights))
    },
    addMultilayerInterLink = function(layer1, n, layer2, weight) {
      invisible(im_add_multilayer_inter_link(ptr, layer1, n, layer2, as.numeric(weight)))
    },
    addMultilayerInterLinks = function(layers1, nodes, layers2, weights) {
      invisible(im_add_multilayer_inter_links(ptr, layers1, nodes, layers2, weights))
    },
    setBipartiteStartId = function(start_id) invisible(im_set_bipartite_start_id(ptr, start_id)),
    setInitialPartition = function(node_ids, module_ids) {
      invisible(im_set_initial_partition(ptr, node_ids, module_ids))
    },
    setMultilayerInitialPartition = function(layer_ids, node_ids, module_ids) {
      invisible(im_set_multilayer_initial_partition(ptr, layer_ids, node_ids, module_ids))
    },
    getInitialPartitionNodeIds = function() im_get_initial_partition_node_ids(ptr),

    getModules = function(level = 1L, states = FALSE) im_get_modules(ptr, as.integer(level), states),
    getMultilevelModules = function(states = FALSE) im_get_multilevel_modules(ptr, states),
    getNodeData = function(level = 1L, states = FALSE) im_get_node_data(ptr, as.integer(level), states),
    getLinkResults = function() im_get_link_results(ptr),
    getName = function(id) im_get_name(ptr, id),
    getNames = function() im_get_names(ptr),
    getStateNames = function() im_get_state_names(ptr),

    codelength = function() im_codelength(ptr),
    codelengths = function() {
      values <- im_codelengths(ptr)
      list(size = function() length(values), "__getitem__" = function(i) values[[i + 1L]])
    },
    getIndexCodelength = function() im_index_codelength(ptr),
    getModuleCodelength = function() im_module_codelength(ptr),
    getHierarchicalCodelength = function() im_hierarchical_codelength(ptr),
    getOneLevelCodelength = function() im_one_level_codelength(ptr),
    getRelativeCodelengthSavings = function() im_relative_codelength_savings(ptr),
    getEntropyRate = function() im_entropy_rate(ptr),
    getMaxEntropy = function() im_max_entropy(ptr),
    numTopModules = function() im_num_top_modules(ptr),
    numNonTrivialTopModules = function() im_num_non_trivial_top_modules(ptr),
    numLevels = function() im_num_levels(ptr),
    maxTreeDepth = function() im_max_tree_depth(ptr),
    numLeafNodes = function() im_num_leaf_nodes(ptr),

    writeClu = function(filename = "", states = FALSE, level = 1L) {
      im_write_clu(ptr, filename, states, as.integer(level))
    },
    writeTree = function(filename = "", states = FALSE) im_write_tree(ptr, filename, states),
    writeFlowTree = function(filename = "", states = FALSE) im_write_flow_tree(ptr, filename, states),
    writeNewickTree = function(filename = "", states = FALSE) im_write_newick_tree(ptr, filename, states),
    writeJsonTree = function(filename = "", states = FALSE) im_write_json_tree(ptr, filename, states),
    writeCsvTree = function(filename = "", states = FALSE) im_write_csv_tree(ptr, filename, states)
  )
  list2env(self, parent = emptyenv())
}

runCli <- function(flags) im_run_cli(as.character(flags))

initRLogging <- function() invisible(im_init_r_logging())
