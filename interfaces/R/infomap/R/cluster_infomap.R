#' Cluster a network with Infomap
#'
#' @description
#' High-level helper for the common case: pass an edge list, run Infomap,
#' and get a compact result object with node assignments and summary fields.
#'
#' @details
#' For `data.frame` and `matrix` inputs, the first two columns are treated
#' as source and target node ids. Node ids must be numeric or integer and
#' are passed through to the low-level [Infomap()] API unchanged. If
#' `weight = NULL`, a third edge-list column is used as weight when present;
#' otherwise all links get weight `1`.
#'
#' For `igraph` inputs, this function delegates to `Infomap$add_igraph()`,
#' which makes each vertex a state node: `nodes$state_id` holds R igraph's
#' 1-indexed vertex ids, and the `mapping` field maps them to vertex names.
#' `modules` has one top module per vertex and, like `initial_partition`,
#' keys vertices as `igraph::membership()` does: by vertex name when the
#' graph has names, else by vertex id. This holds for state networks, with
#' `phys_id` and `layer_id` vertex attributes, too; their physical nodes are
#' in `nodes$node_id`.
#'
#' @param edges A data frame, matrix, or igraph graph.
#' @param weight Edge weight column. For data frames, use a column name or
#'   numeric column index. For matrices, use a numeric column index. Set
#'   `FALSE` to ignore weights. For igraph graphs, use the edge attribute
#'   name, `NULL` to use `"weight"` when present, or `FALSE` to ignore
#'   igraph edge weights. A named attribute that the graph lacks is an
#'   error.
#' @param e.weights Alias for `weight`, provided for familiarity with
#'   `igraph::cluster_infomap()`. For igraph inputs, this can be an edge
#'   attribute name or a numeric vector with one value per edge. Do not
#'   pass both `weight` and `e.weights`.
#' @param v.weights Vertex weights are not supported by this high-level
#'   helper yet.
#' @param nb.trials Alias for the Infomap `num_trials` option, provided for
#'   familiarity with `igraph::cluster_infomap()`. Do not pass both
#'   `nb.trials` and `num_trials`.
#' @param args Optional raw CLI argument string passed to [Infomap()].
#' @param opts Optional options list from [infomap_options()].
#' @param tibble If `TRUE`, return `nodes` as a tibble (requires the
#'   `tibble` package). Default `FALSE` returns a plain data frame.
#' @param initial_partition Optional partition: where the optimizer starts,
#'   or, with `no_infomap = TRUE`, the partition whose codelength is
#'   calculated. Give a vector of module ids keyed like `modules` in the
#'   result: by node id for an edge list; for an igraph graph by vertex name,
#'   or by vertex id when it has no names, as `igraph::membership()` returns
#'   it. An unnamed vector gives one module per vertex, in vertex order. A
#'   data frame or matrix with columns `node_id` and `module_id` is keyed by
#'   node id, or by state id when it has a `state_id` column, as `nodes`
#'   has. A node listed more than once gets the module of its last entry,
#'   with a warning.
#' @param ... Named option overrides forwarded to [Infomap()].
#'
#' @return An object of class `"infomap_result"` with fields `nodes`,
#'   `modules`, `codelength`, `num_top_modules`, `model`, and related
#'   summary fields. `modules` has one top module id per node, or per vertex
#'   for an igraph graph, keyed like `initial_partition`, so it can be passed
#'   back as one.
#'   All fields can be saved with `saveRDS()` except `model`, the [Infomap()]
#'   object, which works only in the R process that created it.
#'
#' @examples
#' edges <- data.frame(
#'   source = c(1, 1, 2, 3, 4, 4, 5),
#'   target = c(2, 3, 3, 4, 5, 6, 6)
#' )
#' result <- cluster_infomap(edges, silent = TRUE, num_trials = 5)
#' result$codelength
#' result$modules
#' as.data.frame(result)
#'
#' # Score a given partition instead of searching for one.
#' merged <- c(`1` = 1, `2` = 1, `3` = 1, `4` = 1, `5` = 1, `6` = 1)
#' scored <- cluster_infomap(
#'   edges,
#'   initial_partition = merged,
#'   no_infomap = TRUE,
#'   silent = TRUE
#' )
#' scored$codelength
#' @export
cluster_infomap <- function(
  edges,
  weight = NULL,
  e.weights = NULL,
  v.weights = NULL,
  nb.trials = NULL,
  args = NULL,
  opts = NULL,
  tibble = FALSE,
  initial_partition = NULL,
  ...
) {
  call_options <- list(...)
  if (!is.null(e.weights)) {
    if (!is.null(weight)) {
      stop("Pass only one of `weight` and `e.weights`.", call. = FALSE)
    }
    weight <- e.weights
  }
  if (!is.null(v.weights)) {
    stop(
      "`v.weights` is not supported by cluster_infomap() yet. ",
      "Use the low-level Infomap API to set node weights.",
      call. = FALSE
    )
  }
  if (!is.null(nb.trials)) {
    if (!is.null(call_options$num_trials)) {
      stop("Pass only one of `num_trials` and `nb.trials`.", call. = FALSE)
    }
    call_options$num_trials <- nb.trials
  }

  im <- do.call(Infomap, c(list(args = args, opts = opts), call_options))
  mapping <- .add_cluster_input(im, edges, weight)
  im$run(
    initial_partition = .partition_by_state_id(initial_partition, mapping)
  )
  .infomap_result(im, tibble, mapping)
}

# The result of cluster_infomap() and cluster_infomap_multilayer(). An igraph
# graph's modules are keyed by vertex (.vertex_modules()); other input's by
# node id, or by state id on a higher-order network, so that `modules` is a
# partition Infomap$run(initial_partition =) takes back.
.infomap_result <- function(im, tibble, mapping) {
  out <- list(
    nodes = as.data.frame(im, tibble = tibble),
    modules = if (is.null(mapping)) {
      im$get_modules(states = im$have_memory)
    } else {
      .vertex_modules(im, mapping)
    },
    codelength = im$codelength,
    index_codelength = im$index_codelength,
    module_codelength = im$module_codelength,
    one_level_codelength = im$one_level_codelength,
    relative_codelength_savings = im$relative_codelength_savings,
    num_top_modules = im$num_top_modules,
    num_nodes = im$num_nodes,
    num_links = im$num_links,
    num_levels = im$num_levels,
    mapping = mapping,
    model = im
  )
  class(out) <- "infomap_result"
  out
}

#' @param x An `infomap_result` object.
#' @rdname cluster_infomap
#' @method print infomap_result
#' @export
print.infomap_result <- function(x, ...) {
  cat("<infomap_result>\n")
  cat("  nodes:", x$num_nodes, "\n")
  cat("  links:", x$num_links, "\n")
  cat("  modules:", x$num_top_modules, "\n")
  cat("  codelength:", format(x$codelength, digits = 6), "\n")
  invisible(x)
}

#' @param object An `infomap_result` object.
#' @rdname cluster_infomap
#' @method summary infomap_result
#' @export
summary.infomap_result <- function(object, ...) {
  out <- data.frame(
    num_nodes = object$num_nodes,
    num_links = object$num_links,
    num_top_modules = object$num_top_modules,
    num_levels = object$num_levels,
    codelength = object$codelength,
    one_level_codelength = object$one_level_codelength,
    relative_codelength_savings = object$relative_codelength_savings,
    stringsAsFactors = FALSE
  )
  class(out) <- c("summary.infomap_result", class(out))
  out
}

#' @param row.names Standard `as.data.frame` argument; ignored.
#' @param optional Standard `as.data.frame` argument; ignored.
#' @rdname cluster_infomap
#' @method as.data.frame infomap_result
#' @export
as.data.frame.infomap_result <- function(
  x,
  row.names = NULL,
  optional = FALSE,
  ...
) {
  x$nodes
}

#' Cluster a multilayer network with Infomap
#'
#' @description
#' High-level helper for multilayer networks: pass a single data frame
#' (or matrix / tibble) of multilayer edges, run Infomap, and get an
#' `infomap_result` whose `nodes` data frame includes a `layer_id`
#' column.
#'
#' @details
#' Two input formats are recognised by column name (case-sensitive):
#'
#' * **Full multilayer**: columns `layer_from`, `node_from`, `layer_to`,
#'   `node_to`, plus an optional weight column. Each row is an arbitrary
#'   `(layer, node) -> (layer, node)` link, routed via
#'   `Infomap$add_multilayer_links()`. Use this format to mix
#'   intra-layer links (same `layer_from`/`layer_to`) and inter-layer
#'   links (same `node_from`/`node_to` across different layers) in a
#'   single edge list.
#' * **Intra-layer only**: columns `layer`, `node_from`, `node_to`, plus
#'   an optional weight column. Every row is a link within one layer,
#'   routed via `Infomap$add_multilayer_intra_links()`. With no explicit
#'   inter-layer links, Infomap couples layers via
#'   `multilayer_relax_rate` (default 0.15).
#'
#' Data-frame columns may appear in any order. Matrix inputs are interpreted
#' positionally with 3 columns for unweighted intra-layer links and 4 or 5
#' columns for full multilayer links. Use a data frame for weighted
#' intra-layer-only inputs.
#'
#' For more exotic setups (e.g. weighted inter-layer couplings via
#' `add_multilayer_inter_links()`), use the lower-level [Infomap()] R6
#' API directly.
#'
#' @param multilayer_edges A data frame, tibble, or matrix of multilayer
#'   edges in one of the formats above.
#' @param weight Edge weight column name or numeric column index. Set
#'   `FALSE` to ignore weights. If `NULL` (default), uses a data-frame column
#'   named `weight` when present, then falls back to a single non-format
#'   data-frame column, then to weight `1`.
#' @param args Optional raw CLI argument string passed to [Infomap()].
#' @param opts Optional options list from [infomap_options()].
#' @param tibble If `TRUE`, return `nodes` as a tibble (requires the
#'   `tibble` package). Default `FALSE` returns a plain data frame.
#' @param initial_partition Optional partition: where the optimizer starts,
#'   or, with `no_infomap = TRUE`, the partition whose codelength is
#'   calculated. Give the forms `Infomap$run()` takes: a vector of module
#'   ids keyed by state id, such as `modules` of an earlier result, or a
#'   data frame or matrix with columns `layer_id`, `node_id` and
#'   `module_id`, or `state_id` and `module_id`, such as `nodes` of an
#'   earlier result.
#' @param ... Named option overrides forwarded to [Infomap()].
#'
#' @return An object of class `"infomap_result"`. The `nodes` field
#'   includes a `layer_id` column. `modules` has one top module id per state
#'   node, keyed by state id, so it can be passed back as
#'   `initial_partition`; `nodes` maps each state id to its layer and
#'   physical node.
#'
#' @examples
#' # Intra-layer only: two triangles, one per layer.
#' intra <- data.frame(
#'   layer     = c(1, 1, 1, 2, 2, 2),
#'   node_from = c(1, 2, 3, 1, 2, 3),
#'   node_to   = c(2, 3, 1, 2, 3, 1)
#' )
#' result <- cluster_infomap_multilayer(intra, silent = TRUE, num_trials = 3)
#' result$codelength
#' as.data.frame(result)
#'
#' # Full multilayer: intra-layer triangles + inter-layer couplings.
#' edges <- data.frame(
#'   layer_from = c(1, 1, 1, 2, 2, 2, 1, 1, 1),
#'   node_from  = c(1, 2, 3, 1, 2, 3, 1, 2, 3),
#'   layer_to   = c(1, 1, 1, 2, 2, 2, 2, 2, 2),
#'   node_to    = c(2, 3, 1, 2, 3, 1, 1, 2, 3),
#'   weight     = c(1, 1, 1, 1, 1, 1, 0.5, 0.5, 0.5)
#' )
#' result <- cluster_infomap_multilayer(edges, silent = TRUE, num_trials = 3)
#' result$num_top_modules
#' @export
cluster_infomap_multilayer <- function(
  multilayer_edges,
  weight = NULL,
  args = NULL,
  opts = NULL,
  tibble = FALSE,
  initial_partition = NULL,
  ...
) {
  call_options <- list(...)
  im <- do.call(Infomap, c(list(args = args, opts = opts), call_options))
  .add_multilayer_input(im, multilayer_edges, weight)
  im$run(initial_partition = initial_partition)
  .infomap_result(im, tibble, mapping = NULL)
}

#' Convert an Infomap result to igraph communities
#'
#' @description
#' Converts an `infomap_result` created from an igraph graph to an igraph
#' `communities` object.
#'
#' @param x An `infomap_result` object.
#' @param graph The same igraph graph passed to [cluster_infomap()].
#' @param ... Unused.
#'
#' @return An igraph `communities` object.
#' @examples
#' if (requireNamespace("igraph", quietly = TRUE)) {
#'   graph <- igraph::make_graph(c(1, 2, 2, 3, 3, 1), directed = FALSE)
#'   result <- cluster_infomap(graph, silent = TRUE)
#'   as_communities(result, graph)
#' }
#' @export
as_communities <- function(x, graph, ...) {
  UseMethod("as_communities")
}

#' @rdname as_communities
#' @method as_communities infomap_result
#' @export
as_communities.infomap_result <- function(x, graph, ...) {
  x$model$as_communities(graph)
}

# Adds the links in `edges`, and returns the vertex names of an igraph graph.
.add_cluster_input <- function(im, edges, weight) {
  if (inherits(edges, "igraph")) {
    return(im$add_igraph(edges, weight = weight))
  }
  if (!is.data.frame(edges) && !is.matrix(edges)) {
    stop(
      "`edges` must be a data.frame, matrix, or igraph graph.",
      call. = FALSE
    )
  }
  if (ncol(edges) < 2L) {
    stop(
      "`edges` must have at least two columns (source, target).",
      call. = FALSE
    )
  }
  default_weight <- if (ncol(edges) >= 3L) 3L
  im$add_links(.link_table(edges, 1:2, weight, default_weight))
  NULL
}

# cluster_infomap() keys an igraph graph's vertices as igraph::membership()
# does: by vertex name, or by vertex id when the graph has no names. That is
# the `mapping` add_igraph() returns, in vertex order. add_igraph() makes
# vertex i state i, also on state networks, so a vertex's module is its
# state's, and a position in `mapping` is a state id.

# Top modules, one per vertex, keyed by vertex.
.vertex_modules <- function(im, mapping) {
  modules <- im$get_modules(states = TRUE)
  names(modules) <- unname(mapping)[as.integer(names(modules))]
  modules
}

# An initial_partition keyed by vertex as the state id table Infomap$run()
# takes. An unnamed vector is in vertex order. Tables, and the partition of
# an edge list (no mapping), pass through.
.partition_by_state_id <- function(partition, mapping) {
  if (
    is.null(mapping) ||
      is.null(partition) ||
      !is.atomic(partition) ||
      is.matrix(partition)
  ) {
    return(partition)
  }
  if (is.null(names(partition))) {
    if (length(partition) != length(mapping)) {
      stop(
        "An unnamed initial_partition gives one module per vertex, in ",
        "vertex order: the graph has ",
        length(mapping),
        " vertices, but it has ",
        length(partition),
        " values.",
        call. = FALSE
      )
    }
    state_id <- seq_along(partition)
  } else {
    state_id <- match(names(partition), mapping)
    unknown <- unique(names(partition)[is.na(state_id)])
    if (length(unknown) > 0L) {
      shown <- unknown[seq_len(min(3L, length(unknown)))]
      stop(
        "initial_partition names vertices the graph does not have: ",
        paste(shown, collapse = ", "),
        if (length(unknown) > length(shown)) ", ...",
        ". Key vertices by name, or by vertex id when the graph has no names.",
        call. = FALSE
      )
    }
  }
  data.frame(state_id = state_id, module_id = as.vector(partition))
}

# The columns of `edges` that the add_*_links() methods take, which check their
# values: the id columns at `ids`, and the weight column if there is one.
.link_table <- function(edges, ids, weight, default_weight) {
  columns <- c(ids, .weight_column(edges, weight, default_weight))
  if (is.matrix(edges)) edges[, columns, drop = FALSE] else edges[columns]
}

# Where the weights are in `edges`, NULL for links without weights.
.weight_column <- function(edges, weight, default) {
  if (identical(weight, FALSE)) {
    return(NULL)
  }
  if (is.null(weight)) {
    return(default)
  }
  if (is.character(weight) && length(weight) == 1L && is.data.frame(edges)) {
    if (!weight %in% names(edges)) {
      stop("`weight` column not found in the links.", call. = FALSE)
    }
    return(match(weight, names(edges)))
  }
  if (is.numeric(weight) && length(weight) == 1L) {
    index <- as.integer(weight)
    if (is.na(index) || index < 1L || index > ncol(edges)) {
      stop("`weight` column index is out of bounds.", call. = FALSE)
    }
    return(index)
  }
  stop(
    "`weight` must be NULL, FALSE, a column name, or a column index.",
    call. = FALSE
  )
}

.MULTILAYER_FULL_COLS <- c("layer_from", "node_from", "layer_to", "node_to")
.MULTILAYER_INTRA_COLS <- c("layer", "node_from", "node_to")

.add_multilayer_input <- function(im, edges, weight) {
  if (!is.data.frame(edges) && !is.matrix(edges)) {
    stop(
      "`multilayer_edges` must be a data.frame, tibble, or matrix.",
      call. = FALSE
    )
  }
  if (nrow(edges) == 0L) {
    stop("`multilayer_edges` must have at least one row.", call. = FALSE)
  }

  format <- .detect_multilayer_format(edges)
  id_names <- if (format == "full") {
    .MULTILAYER_FULL_COLS
  } else {
    .MULTILAYER_INTRA_COLS
  }
  if (is.matrix(edges)) {
    ids <- seq_along(id_names)
    default_weight <- if (ncol(edges) > length(ids)) length(ids) + 1L
  } else {
    ids <- match(id_names, names(edges))
    others <- which(!names(edges) %in% id_names)
    default_weight <- if ("weight" %in% names(edges)) {
      match("weight", names(edges))
    } else if (length(others) == 1L) {
      others
    }
  }
  links <- .link_table(edges, ids, weight, default_weight)
  if (format == "full") {
    im$add_multilayer_links(links)
  } else {
    im$add_multilayer_intra_links(links)
  }
  invisible(NULL)
}

.detect_multilayer_format <- function(edges) {
  if (is.matrix(edges)) {
    nc <- ncol(edges)
    if (nc == 3L) {
      return("intra")
    }
    if (nc %in% c(4L, 5L)) {
      return("full")
    }
    stop(
      "Multilayer matrix input must have 3 columns ",
      "(layer, node_from, node_to) for unweighted intra-layer links or ",
      "4-5 columns (layer_from, node_from, layer_to, node_to, [weight]) ",
      "for full multilayer links. Use a data frame for weighted ",
      "intra-layer-only input.",
      call. = FALSE
    )
  }

  cols <- names(edges)
  has_full <- all(.MULTILAYER_FULL_COLS %in% cols)
  has_intra <- all(.MULTILAYER_INTRA_COLS %in% cols) &&
    !any(c("layer_from", "layer_to") %in% cols)

  if (has_full) {
    return("full")
  }
  if (has_intra) {
    return("intra")
  }

  stop(
    "`multilayer_edges` must have either columns ",
    "{layer_from, node_from, layer_to, node_to} for a full multilayer ",
    "edge list, or {layer, node_from, node_to} for an intra-layer-only ",
    "edge list. An optional `weight` column is supported in both cases.",
    call. = FALSE
  )
}
