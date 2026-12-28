# Reads the network a caller gives, as links, nodes or an initial partition, into
# the columns the engine takes.

# An initial partition as the id columns the engine takes: node_id and
# module_id, plus layer_id for a multilayer partition keyed by physical node
# (NULL otherwise), from a named integer vector or a table of id columns.
# Without layers the engine reads the ids as state ids, which are the node
# ids of a first-order network, so a vector has the shape
# get_modules(states = TRUE) returns. cluster_infomap() turns igraph's
# vertex keys into state ids first (.partition_by_state_id()). The engine
# matches the ids to nodes, applies the last row of a repeated node and
# places unlisted nodes, so this only checks that the ids are ids. NULL, or
# an empty value, is the empty partition.
.as_initial_partition_columns <- function(value) {
  if (is.null(value) || NROW(value) == 0L) {
    return(list(
      layer_id = NULL,
      node_id = integer(0L),
      module_id = integer(0L)
    ))
  }
  if (is.data.frame(value) || is.matrix(value)) {
    return(.initial_partition_table_columns(value))
  }
  if (!is.atomic(value) || is.null(names(value))) {
    stop(
      "initial_partition must be a named integer vector of module ids, ",
      "named by node id (state id on a state network, the shape ",
      "get_modules(states = TRUE) returns), a data frame or matrix of node ",
      "and module ids, or NULL.",
      call. = FALSE
    )
  }
  list(
    layer_id = NULL,
    node_id = .as_ids(names(value), "initial_partition node id"),
    module_id = .as_ids(unname(value), "initial_partition module id")
  )
}

# Columns are matched by name, and otherwise by position: (node_id,
# module_id), or (layer_id, node_id, module_id) for a multilayer network. A
# state_id column keys the partition when present, since a state id names
# one node on every network, so a modified as.data.frame(im) round-trips on
# state and multilayer networks too. The engine reads ids without layers as
# state ids.
.initial_partition_table_columns <- function(value) {
  names_in <- colnames(value)
  if (all(c("state_id", "module_id") %in% names_in)) {
    columns <- c("state_id", "module_id")
  } else if (all(c("node_id", "module_id") %in% names_in)) {
    columns <- c(
      if ("layer_id" %in% names_in) "layer_id",
      "node_id",
      "module_id"
    )
  } else if (ncol(value) %in% c(2L, 3L)) {
    columns <- seq_len(ncol(value))
  } else {
    stop(
      "An initial_partition table needs columns node_id and module_id ",
      "(and layer_id for a multilayer network), or exactly 2 columns ",
      "(node_id, module_id) or 3 columns (layer_id, node_id, module_id).",
      call. = FALSE
    )
  }
  values <- .network_input_columns(value, columns)
  n <- length(values)
  list(
    layer_id = if (n == 3L) {
      .as_ids(values[[1L]], "initial_partition layer id")
    },
    node_id = .as_ids(values[[n - 1L]], "initial_partition node id"),
    module_id = .as_ids(values[[n]], "initial_partition module id")
  )
}

# Node input. The node methods read their input into rows, one per node, and
# hand the engine whole columns: one call per batch instead of one per node.

# The arguments of one add_node() call as a row; NULL leaves that column unset.
.node_row <- function(node_id, name = NULL, teleportation_weight = NULL) {
  list(
    node_id = node_id,
    name = if (!is.null(name)) as.character(name),
    teleportation_weight = if (!is.null(teleportation_weight)) {
      .as_weight(teleportation_weight, "`teleportation_weight`")
    }
  )
}

# The arguments of one add_state_node() call as a row; NULL leaves that column
# unset.
.state_node_row <- function(
  state_id,
  node_id,
  name = NULL,
  teleportation_weight = NULL
) {
  list(
    state_id = state_id,
    node_id = node_id,
    name = if (!is.null(name)) as.character(name),
    teleportation_weight = if (!is.null(teleportation_weight)) {
      .as_weight(teleportation_weight, "`teleportation_weight`")
    }
  )
}

# Adds rows in order through add(), whose arguments are the rows' fields: one
# call per run of consecutive rows that give the same fields, each field a
# column, NULL where the run does not give it. Usual input gives the same
# fields throughout: one call.
.add_rows <- function(rows, add) {
  if (length(rows) == 0L) {
    return(invisible())
  }
  fields <- names(rows[[1L]])
  given <- lapply(fields, function(field) {
    vapply(rows, function(row) !is.null(row[[field]]), logical(1L))
  })
  run_lengths <- rle(do.call(paste, unname(given)))$lengths
  runs <- split(seq_along(rows), rep(seq_along(run_lengths), run_lengths))
  for (run in runs) {
    columns <- lapply(fields, function(field) {
      unlist(lapply(rows[run], `[[`, field))
    })
    names(columns) <- fields
    do.call(add, columns)
  }
}

# set_name()'s name: NULL clears the name.
.name_value <- function(name) {
  if (is.null(name)) "" else as.character(name)
}

# The layer id and node id of one multilayer node.
.as_multilayer_node <- function(node) {
  if (length(node) != 2L) {
    stop(
      "Each multilayer node must contain 2 values: layer id and node id.",
      call. = FALSE
    )
  }
  .as_ids(node, "multilayer node")
}

.network_input_columns <- function(input, columns) {
  if (is.matrix(input)) {
    lapply(columns, function(index) input[, index])
  } else {
    lapply(columns, function(index) input[[index]])
  }
}

.network_input_require_numeric <- function(columns, message) {
  if (!all(vapply(columns, is.numeric, logical(1L)))) {
    stop(message, call. = FALSE)
  }
}

.network_input_weights <- function(input, weight_index, count, message) {
  if (ncol(input) == weight_index) {
    weights <- if (is.matrix(input)) {
      input[, weight_index]
    } else {
      input[[weight_index]]
    }
    if (!is.numeric(weights)) {
      stop(message, call. = FALSE)
    }
    as.numeric(weights)
  } else {
    rep(1.0, count)
  }
}

.network_input_validate_entry_lengths <- function(entries, allowed, message) {
  lengths <- lengths(entries, use.names = FALSE)
  if (!all(lengths %in% allowed)) {
    stop(message, call. = FALSE)
  }
  lengths
}

.network_input_scalar_numeric <- function(
  entry,
  index,
  scalar_message,
  numeric_message
) {
  value <- entry[[index]]
  if (length(value) != 1L) {
    stop(scalar_message, call. = FALSE)
  }
  if (!is.numeric(value)) {
    stop(numeric_message, call. = FALSE)
  }
  value
}

# Link input. The four add_*_links() methods differ in what their columns mean,
# which .LINK_KINDS says once per kind of link; .link_columns() reads the input.
#
#   name           what a link of the kind is called in an error
#   columns        what each id column of a table holds, as .as_ids() names it
#   shape_message, id_column_message
#                  the errors for a table
#   read_rows      reads a list with one entry per link
#   value_names, length_message, id_message, weight_message
#                  what an entry holds, and the errors for a list
.LINK_KINDS <- list(
  link = list(
    name = "link",
    columns = c("node id", "node id"),
    shape_message = "`links` matrix/data.frame must have 2 or 3 columns (source, target, [weight]).",
    id_column_message = "`links` source/target columns must be numeric/integer.",
    read_rows = function(...) .read_flat_link_rows(...),
    value_names = c("source", "target"),
    length_message = "Each link must contain 2 or 3 values: source, target, and optional weight.",
    id_message = "`links` source/target values must be numeric/integer.",
    weight_message = "`links` weight values must be numeric."
  ),
  multilayer_intra = list(
    name = "multilayer intra-link",
    columns = c("layer id", "node id", "node id"),
    shape_message = "`links` matrix/data.frame must have 3 or 4 columns (layer, source_node, target_node, [weight]).",
    id_column_message = "`links` multilayer intra-link id columns must be numeric/integer.",
    read_rows = function(...) .read_flat_link_rows(...),
    value_names = c("layer", "source node", "target node"),
    length_message = "Each multilayer intra-link must contain 3 or 4 values: layer, source node, target node, and optional weight.",
    id_message = "Multilayer intra-link id values must be numeric/integer.",
    weight_message = "Multilayer intra-link weight values must be numeric."
  ),
  multilayer_inter = list(
    name = "multilayer inter-link",
    columns = c("layer id", "node id", "layer id"),
    shape_message = "`links` matrix/data.frame must have 3 or 4 columns (source_layer, node, target_layer, [weight]).",
    id_column_message = "`links` multilayer inter-link id columns must be numeric/integer.",
    read_rows = function(...) .read_flat_link_rows(...),
    value_names = c("source layer", "node", "target layer"),
    length_message = "Each multilayer inter-link must contain 3 or 4 values: source layer, node, target layer, and optional weight.",
    id_message = "Multilayer inter-link id values must be numeric/integer.",
    weight_message = "Multilayer inter-link weight values must be numeric."
  ),
  multilayer = list(
    name = "multilayer link",
    columns = c("layer id", "node id", "layer id", "node id"),
    shape_message = "`links` matrix/data.frame must have 4 or 5 columns (source_layer, source_node, target_layer, target_node, [weight]).",
    id_column_message = "`links` multilayer id columns must be numeric/integer.",
    read_rows = function(...) .read_paired_link_rows(...),
    length_message = "Each multilayer link must contain 2 or 3 values: source node, target node, and optional weight.",
    weight_message = "Multilayer link weight values must be numeric."
  )
)

# The links in `input`, a table or a list with one entry per link, as the columns
# the engine takes: checked ids and then the weights, 1 where none is given.
.link_columns <- function(input, kind) {
  num_ids <- length(kind$columns)
  if (is.matrix(input) || is.data.frame(input)) {
    if (!ncol(input) %in% (num_ids + 0:1)) {
      stop(kind$shape_message, call. = FALSE)
    }
    ids <- .network_input_columns(input, seq_len(num_ids))
    .network_input_require_numeric(ids, kind$id_column_message)
    weights <- .network_input_weights(
      input,
      num_ids + 1L,
      length(ids[[1L]]),
      "`links` weight column must be numeric."
    )
  } else {
    columns <- kind$read_rows(input, kind)
    ids <- columns[seq_len(num_ids)]
    weights <- columns[[num_ids + 1L]]
  }
  c(
    Map(.as_ids, ids, kind$columns, USE.NAMES = FALSE),
    list(as.numeric(weights))
  )
}

# The weight at `weight_index` of each entry, 1 for an entry without one.
.read_row_weights <- function(entries, weight_index, kind) {
  vapply(
    entries,
    function(entry) {
      if (length(entry) < weight_index) {
        return(1.0)
      }
      .network_input_scalar_numeric(
        entry,
        weight_index,
        paste0("Each ", kind$name, " weight value must be scalar."),
        kind$weight_message
      )
    },
    numeric(1L)
  )
}

# Rows with the values one after the other: c(source, target, weight).
.read_flat_link_rows <- function(entries, kind) {
  value_names <- kind$value_names
  lengths <- .network_input_validate_entry_lengths(
    entries,
    length(value_names) + 0:1,
    kind$length_message
  )

  # Rows that are plain number vectors need no check of each value, and are read
  # as one long vector: value `index` of a row stands `index` after the row before.
  is_plain <- function(entry) is.numeric(entry) && !is.object(entry)
  if (all(vapply(entries, is_plain, logical(1L)))) {
    flat <- as.numeric(unlist(entries, use.names = FALSE))
    before <- cumsum(lengths) - lengths
    weights <- rep(1.0, length(entries))
    weighted <- lengths > length(value_names)
    weights[weighted] <- flat[(before + lengths)[weighted]]
    values <- lapply(seq_along(value_names), function(index) {
      flat[before + index]
    })
    return(c(values, list(weights)))
  }

  values <- lapply(
    seq_along(value_names),
    function(index) {
      vapply(
        entries,
        function(entry) {
          .network_input_scalar_numeric(
            entry,
            index,
            paste0(
              "Each ",
              kind$name,
              " ",
              value_names[[index]],
              " value must be scalar."
            ),
            kind$id_message
          )
        },
        numeric(1L)
      )
    }
  )
  weights <- .read_row_weights(entries, length(value_names) + 1L, kind)
  c(values, list(weights))
}

.network_input_multilayer_node_value <- function(node, name, index) {
  if (length(node) != 2L) {
    stop(
      "Each multilayer node must contain 2 values: layer id and node id.",
      call. = FALSE
    )
  }
  .network_input_scalar_numeric(
    node,
    index,
    paste0("Each multilayer ", name, " value must be scalar."),
    "Multilayer layer/node values must be numeric/integer."
  )
}

# Rows of two multilayer nodes: list(source_node, target_node, weight).
.read_paired_link_rows <- function(entries, kind) {
  .network_input_validate_entry_lengths(entries, 2:3, kind$length_message)
  read <- function(end, name, index) {
    vapply(
      entries,
      function(entry) {
        .network_input_multilayer_node_value(entry[[end]], name, index)
      },
      numeric(1L)
    )
  }
  list(
    read(1L, "source layer", 1L),
    read(1L, "source node", 2L),
    read(2L, "target layer", 1L),
    read(2L, "target node", 2L),
    .read_row_weights(entries, 3L, kind)
  )
}
