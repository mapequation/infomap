# The engine and its network through the C interface, under the names that the SWIG
# bindings have, so that the rest of the package does not know which of them it runs on.

InfomapWrapper <- function(flags) {
  .engine_handle(.Call("infomap_r_new", flags, PACKAGE = "infomap"))
}

.engine_handle <- function(session) .handle(session, .ENGINE_METHODS)

.network_handle <- function(session) .handle(session, .NETWORK_METHODS)

.handle <- function(session, methods) {
  structure(list(session, methods), class = "infomap_handle")
}

#' @export
`$.infomap_handle` <- function(x, name) {
  session <- .subset2(x, 1L)
  method <- .subset2(x, 2L)[[name]]
  if (is.null(method)) {
    stop("The Infomap handle has no method ", name, "().", call. = FALSE)
  }
  function(...) method(session, ...)
}

#' @export
print.infomap_handle <- function(x, ...) {
  cat("<Infomap handle>\n")
  invisible(x)
}

# The library sends the log to the console of R from when it is loaded
initRLogging <- function() invisible(NULL)

runCli <- function(flags) {
  .Call("infomap_r_main", flags, PACKAGE = "infomap")
  0L
}

# Whether the flags choose a flow model, which a directed igraph graph then leaves as it is
flagsSetFlowModel <- function(flags) {
  session <- .Call("infomap_r_new", flags, PACKAGE = "infomap")
  .get_network(session, "status")$flow_model_is_set
}

.put <- function(session, table, ...) {
  .Call("infomap_r_put", session, FALSE, table, list(...), PACKAGE = "infomap")
}

.get <- function(session, table, ...) {
  .Call("infomap_r_get", session, FALSE, table, list(...), PACKAGE = "infomap")
}

.put_network <- function(session, table, ...) {
  .put_network_columns(session, table, list(...))
}

.put_network_columns <- function(session, table, columns) {
  invisible(.Call(
    "infomap_r_put",
    session,
    TRUE,
    table,
    columns,
    PACKAGE = "infomap"
  ))
}

.get_network <- function(session, table) {
  .Call("infomap_r_get", session, TRUE, table, list(), PACKAGE = "infomap")
}

# A column of names is text, and one of weights is not
.with_names_and_weights <- function(ids, ...) {
  given <- list(...)
  names(given) <- ifelse(vapply(given, is.character, NA), "name", "weight")
  c(ids, given)
}

.by_id <- function(values, ids) {
  names(values) <- as.character(ids)
  values
}

.names_by_id <- function(session, table) {
  names <- .get(session, table)
  .by_id(names$name, names$id)
}

.status_method <- function(column) {
  force(column)
  function(session) .get(session, "status")[[column]]
}

.network_status_method <- function(column) {
  force(column)
  function(session) .get_network(session, "status")[[column]]
}

.links_method <- function(table, ids) {
  force(table)
  force(ids)
  function(session, ...) {
    columns <- list(...)
    names(columns) <- c(ids, "weight")
    .put_network_columns(session, table, columns)
  }
}

.write_method <- function(format) {
  force(format)
  function(session, filename, states) {
    .get(session, "file", format = format, filename = filename, states = states)
  }
}

.INTRA_LINK_IDS <- c("layer_id", "source_node_id", "target_node_id")
.INTER_LINK_IDS <- c("source_layer_id", "node_id", "target_layer_id")
.MULTILAYER_LINK_IDS <- c(
  "source_layer_id",
  "source_node_id",
  "target_layer_id",
  "target_node_id"
)

.NETWORK_METHODS <- list(
  numNodes = .network_status_method("num_nodes"),
  numPhysicalNodes = .network_status_method("num_physical_nodes"),
  numLinks = .network_status_method("num_links"),
  haveMemoryInput = .network_status_method("have_memory_input"),
  bipartiteStartId = .network_status_method("bipartite_start_id"),
  setBipartiteStartId = function(session, id) {
    .put_network(session, "bipartite_start_id", node_id = id)
  },
  readInputData = function(session, filename, accumulate) {
    .put_network(session, "file", filename = filename, accumulate = accumulate)
  },
  addNodes = function(session, ids, ...) {
    columns <- .with_names_and_weights(list(node_id = ids), ...)
    .put_network_columns(session, "nodes", columns)
  },
  addStateNodes = function(session, ids, node_ids, ...) {
    columns <- .with_names_and_weights(
      list(state_id = ids, node_id = node_ids),
      ...
    )
    .put_network_columns(session, "state_nodes", columns)
  },
  addNames = function(session, ids, names) {
    .put_network(session, "names", node_id = ids, name = names)
  },
  addMetaData = function(session, id, category) {
    .put_network(session, "meta_data", node_id = id, meta_data = category)
  },
  addLink = function(session, source, target, weight) {
    added <- .Call(
      "infomap_r_add_link",
      session,
      source,
      target,
      weight,
      PACKAGE = "infomap"
    )
    if (!added) {
      # Says what is wrong
      .NETWORK_METHODS$addLinks(session, source, target, weight)
    }
    invisible(added)
  },
  removeLink = function(session, source, target) {
    .put_network(
      session,
      "removed_links",
      source_id = source,
      target_id = target
    )$removed
  },
  addLinks = .links_method("links", c("source_id", "target_id")),
  addMultilayerLink = .links_method("multilayer_links", .MULTILAYER_LINK_IDS),
  addMultilayerLinks = .links_method("multilayer_links", .MULTILAYER_LINK_IDS),
  addMultilayerIntraLink = .links_method("intra_links", .INTRA_LINK_IDS),
  addMultilayerIntraLinks = .links_method("intra_links", .INTRA_LINK_IDS),
  addMultilayerInterLink = .links_method("inter_links", .INTER_LINK_IDS),
  addMultilayerInterLinks = .links_method("inter_links", .INTER_LINK_IDS)
)

.ENGINE_METHODS <- list(
  network = function(session) .network_handle(session),
  setInitialPartition = function(session, node_ids, module_ids) {
    .put(
      session,
      "initial_partition",
      node_id = node_ids,
      module_id = module_ids
    )
  },
  setMultilayerInitialPartition = function(
    session,
    layer_ids,
    node_ids,
    module_ids
  ) {
    .put(
      session,
      "initial_partition",
      layer_id = layer_ids,
      node_id = node_ids,
      module_id = module_ids
    )
  },
  run = function(session, flags) {
    invisible(.Call("infomap_r_run", session, flags, PACKAGE = "infomap"))
  },
  codelength = .status_method("codelength"),
  codelengths = .status_method("codelengths"),
  getIndexCodelength = .status_method("index_codelength"),
  getModuleCodelength = .status_method("module_codelength"),
  getOneLevelCodelength = .status_method("one_level_codelength"),
  getRelativeCodelengthSavings = .status_method("relative_codelength_savings"),
  getEntropyRate = function(session) .get(session, "entropy_rate")$entropy_rate,
  getMaxEntropy = function(session) .get(session, "entropy_rate")$max_entropy,
  maxTreeDepth = .status_method("num_levels"),
  numTopModules = .status_method("num_top_modules"),
  numNonTrivialTopModules = .status_method("num_non_trivial_top_modules"),
  numLeafNodes = .status_method("num_leaf_nodes"),
  getName = function(session, id) .get(session, "name", id = id)$name,
  getNames = function(session) .names_by_id(session, "names"),
  getStateNames = function(session) .names_by_id(session, "state_names"),
  getModules = function(session, level, states) {
    modules <- .get(session, "modules", level = level, states = states)
    .by_id(modules$module_id, modules$id)
  },
  getMultilevelModules = function(session, states) {
    modules <- .get(session, "multilevel_modules", states = states)
    rows <- rep(seq_along(modules$id), modules$num_levels)
    paths <- split(modules$module_ids_flat, factor(rows, seq_along(modules$id)))
    .by_id(paths, modules$id)
  },
  getNodeData = function(session, level, states) {
    .get(session, "nodes", level = level, states = states)
  },
  getLinkResults = function(session) .get(session, "link_results"),
  writeTree = .write_method("tree"),
  writeFlowTree = .write_method("ftree"),
  writeNewickTree = .write_method("newick"),
  writeJsonTree = .write_method("json"),
  writeCsvTree = .write_method("csv"),
  writeClu = function(session, filename, states, level) {
    .get(
      session,
      "file",
      format = "clu",
      filename = filename,
      states = states,
      level = level
    )
  },
  writeStateNetwork = function(session, filename) {
    .get(session, "file", format = "states", filename = filename)
  },
  writePajekNetwork = function(session, filename, flow) {
    .get(session, "file", format = "network", filename = filename, flow = flow)
  }
)
