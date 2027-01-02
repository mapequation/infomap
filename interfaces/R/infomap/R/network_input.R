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
  .require_multilayer_node(node)
  .as_ids(node, "multilayer node")
}

.require_multilayer_node <- function(node) {
  if (length(node) != 2L) {
    stop(
      "Each multilayer node must contain 2 values: layer id and node id.",
      call. = FALSE
    )
  }
}

.network_input_columns <- function(input, columns) {
  if (is.matrix(input)) {
    lapply(columns, function(index) input[, index])
  } else {
    lapply(columns, function(index) input[[index]])
  }
}

# Link input. What the four add_*_links() methods take differs in the id columns,
# which .LINK_KINDS says once per kind of link; .link_columns() reads the input.
#
#   name     what a link of the kind is called in an error
#   ids      what each id column holds, as .as_ids() names it, by what the column is
#            called in an error
#   paired   an entry of a list has two multilayer nodes, not the ids in a row
.LINK_KINDS <- list(
  link = list(
    name = "link",
    ids = c("source" = "node id", "target" = "node id")
  ),
  multilayer_intra = list(
    name = "multilayer intra-link",
    ids = c(
      "layer" = "layer id",
      "source node" = "node id",
      "target node" = "node id"
    )
  ),
  multilayer_inter = list(
    name = "multilayer inter-link",
    ids = c(
      "source layer" = "layer id",
      "node" = "node id",
      "target layer" = "layer id"
    )
  ),
  multilayer = list(
    name = "multilayer link",
    ids = c(
      "source layer" = "layer id",
      "source node" = "node id",
      "target layer" = "layer id",
      "target node" = "node id"
    ),
    paired = TRUE
  )
)

# The links in `input`, a table or a list with one entry per link, as the columns
# the engine takes: checked ids and then the weights, 1 where none is given.
.link_columns <- function(input, kind) {
  columns <- if (is.matrix(input) || is.data.frame(input)) {
    .read_link_table(input, kind)
  } else {
    .read_link_entries(input, kind)
  }
  weights <- length(columns)
  c(
    Map(.as_ids, columns[-weights], kind$ids, USE.NAMES = FALSE),
    list(as.numeric(columns[[weights]]))
  )
}

.read_link_table <- function(input, kind) {
  num_ids <- length(kind$ids)
  if (!ncol(input) %in% (num_ids + 0:1)) {
    stop(
      sprintf(
        "`links` matrix/data.frame must have %d or %d columns (%s, [weight]).",
        num_ids,
        num_ids + 1L,
        paste(names(kind$ids), collapse = ", ")
      ),
      call. = FALSE
    )
  }
  columns <- .network_input_columns(input, seq_len(ncol(input)))
  .require_numeric_ids(columns[seq_len(num_ids)], names(kind$ids))
  if (length(columns) == num_ids) {
    return(c(columns, list(rep(1.0, nrow(input)))))
  }
  if (!is.numeric(columns[[num_ids + 1L]])) {
    stop("The weight column must be numeric.", call. = FALSE)
  }
  columns
}

.require_numeric_ids <- function(columns, names) {
  for (i in seq_along(columns)) {
    if (!is.numeric(columns[[i]])) {
      stop(
        sprintf("The %s column must be numeric/integer.", names[[i]]),
        call. = FALSE
      )
    }
  }
}

.read_link_entries <- function(entries, kind) {
  num_ids <- length(kind$ids)
  value_names <- if (isTRUE(kind$paired)) {
    c("source node", "target node")
  } else {
    names(kind$ids)
  }
  required <- length(value_names)
  lengths <- lengths(entries, use.names = FALSE)
  if (!all(lengths %in% (required + 0:1))) {
    stop(
      sprintf(
        "Each %s must contain %d or %d values: %s, and optional weight.",
        kind$name,
        required,
        required + 1L,
        paste(value_names, collapse = ", ")
      ),
      call. = FALSE
    )
  }
  if (isTRUE(kind$paired)) {
    entries <- lapply(entries, .unpaired_link)
    lengths <- lengths + num_ids - required
  }

  # Entries that are plain number vectors need no check of each value, and are read
  # as one long vector: value `index` of an entry stands `index` after the entry
  # before.
  if (all(vapply(entries, .is_plain_number, logical(1L)))) {
    flat <- as.numeric(unlist(entries, use.names = FALSE))
    before <- cumsum(lengths) - lengths
    weights <- rep(1.0, length(entries))
    weighted <- lengths > num_ids
    weights[weighted] <- flat[(before + lengths)[weighted]]
    ids <- lapply(seq_len(num_ids), function(index) flat[before + index])
    return(c(ids, list(weights)))
  }

  read <- function(index, name, type) {
    vapply(
      entries,
      function(entry) {
        if (length(entry) < index) {
          return(1.0)
        }
        value <- entry[[index]]
        if (length(value) != 1L) {
          stop(
            sprintf("Each %s %s value must be scalar.", kind$name, name),
            call. = FALSE
          )
        }
        if (!is.numeric(value)) {
          stop(sprintf("The %s values must be %s.", name, type), call. = FALSE)
        }
        value
      },
      numeric(1L)
    )
  }
  c(
    lapply(seq_len(num_ids), function(index) {
      read(index, names(kind$ids)[[index]], "numeric/integer")
    }),
    list(read(num_ids + 1L, "weight", "numeric"))
  )
}

.is_plain_number <- function(x) is.numeric(x) && !is.object(x)

# The ids of list(source_node, target_node, weight) in a row, and the weight.
.unpaired_link <- function(entry) {
  source <- entry[[1L]]
  target <- entry[[2L]]
  .require_multilayer_node(source)
  .require_multilayer_node(target)
  weighted <- length(entry) == 3L
  weight <- if (weighted) entry[[3L]]
  if (
    .is_plain_number(source) &&
      .is_plain_number(target) &&
      (!weighted || .is_plain_number(weight) && length(weight) == 1L)
  ) {
    return(c(source, target, weight))
  }
  # Each value by itself, as c() would read a factor as its codes
  c(as.list(source), as.list(target), if (weighted) list(weight))
}
