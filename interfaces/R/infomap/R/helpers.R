# Internal helpers.

# The tree-level selector was spelled `depth_level` through 2.15. From 2.16 it
# is `level`, matching the Python surface after #789/#1093, and `depth_level`
# is a deprecated alias that leaves the R surface in 3.0 (#757). Every method
# taking the selector routes through here, so the wording and the removal
# notice live in one place. Callers inside the package pass `level`, so the
# package never warns about itself.
#' @noRd
.resolve_level <- function(level, depth_level, method) {
  level <- .as_level(level, "level")
  if (is.null(depth_level)) {
    return(level)
  }
  # Every caller defaults `level` to 1, so a level away from the default means
  # the user typed both spellings. Picking one silently would hide a migration
  # mistake, so refuse.
  if (!identical(level, 1L)) {
    stop(
      "Both `level` and `depth_level` were passed to ",
      method,
      "(); pass `level` alone. `depth_level` is the deprecated spelling.",
      call. = FALSE
    )
  }
  .Deprecated(
    new = "level",
    package = "infomap",
    old = "depth_level",
    msg = paste0(
      "depth_level is deprecated as the tree-level selector on ",
      method,
      "() and leaves the infomap R surface in 3.0; pass level = ",
      depth_level,
      " instead."
    )
  )
  .as_level(depth_level, "depth_level")
}

# The options of one call: `opts`, or the defaults, with the named arguments in
# `overrides` on top.
.resolve_options <- function(opts, overrides) {
  if (is.null(opts)) {
    return(do.call(infomap_options, overrides))
  }
  # Refuses a name that is not an option, as without `opts`.
  do.call(infomap_options, overrides)
  for (name in names(overrides)) {
    opts[[name]] <- overrides[[name]]
  }
  opts
}

# The value `by_id` (a vector named by id) holds for each of `ids`, NA where it
# holds none. The SWIG getters return such vectors, one per C++ call.
#' @noRd
.lookup_by_id <- function(by_id, ids) {
  unname(by_id)[match(as.character(ids), names(by_id))]
}

#' @noRd
plogp <- function(p) {
  out <- numeric(length(p))
  pos <- !is.na(p) & p > 0
  out[pos] <- p[pos] * log2(p[pos])
  out
}

#' @noRd
entropy <- function(p) {
  -sum(plogp(p))
}

#' @noRd
perplexity <- function(p) {
  2^entropy(p)
}

# Top-level helpers exported alongside the Infomap class.

#' Multilayer node helper
#'
#' Convenience constructor for `c(layer_id, node_id)` integer pairs
#' passed to multilayer-link methods.
#'
#' @param layer_id Integer layer id.
#' @param node_id Integer node id.
#' @return A length-2 integer vector with class `"multilayer_node"`.
#' @examples
#' src <- multilayer_node(1L, 2L)
#' tgt <- multilayer_node(1L, 3L)
#' @export
multilayer_node <- function(layer_id, node_id) {
  out <- c(.as_id(layer_id, "layer id"), .as_id(node_id, "node id"))
  names(out) <- c("layer_id", "node_id")
  class(out) <- c("multilayer_node", class(out))
  out
}

#' Run Infomap from the command line
#'
#' Runs Infomap on command-line flags from `commandArgs()` (or the `args`
#' parameter), as the native `Infomap` program does: the first positional
#' argument is the network file and the second the output directory.
#' Useful for invoking the optimizer from `Rscript`:
#' `Rscript -e 'infomap::main()' --args <flags...>`.
#'
#' Each element of `args` is one argument and may hold blanks, such as a
#' file name with a space.
#'
#' @param args Character vector of CLI arguments (default: from `commandArgs()`).
#' @return Invisibly returns `0L`. An invalid argument or a failed run is
#'   an R error.
#' @export
main <- function(args = NULL) {
  if (is.null(args)) {
    args <- commandArgs(trailingOnly = TRUE)
  }
  args <- as.character(args)
  if (anyNA(args)) {
    stop("`args` cannot contain missing values.", call. = FALSE)
  }
  quoted <- vapply(args, .quote_arg, character(1L), USE.NAMES = FALSE)
  invisible(runCli(paste(quoted, collapse = " ")))
}
