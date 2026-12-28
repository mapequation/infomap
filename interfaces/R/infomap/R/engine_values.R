# The values that go to the engine. Every id, weight, level and flag that a method
# hands to a SWIG function passes through a function in this file, which returns
# the value the caller gave or stops.

# Node, state, layer and category ids cross into C++ as R integers, and the SWIG
# wrapper coerces to integer range: a value above .Machine$integer.max becomes
# NA, and every such id then lands on the same node. That silently partitions a
# different network than the caller described -- a 6-node graph with ids around
# 3e9 came back as one node with codelength 0. Validate at the boundary and name
# the offending value instead.
#
# The engine itself accepts the full 32-bit unsigned range; reaching it from R
# would need a change to the generated SWIG typemap, so the representable limit
# is the R integer maximum for now.
.ID_MAX <- .Machine$integer.max

.as_ids <- function(x, what) {
  if (length(x) == 0L) {
    return(integer(0L))
  }
  if (is.factor(x)) {
    x <- as.character(x)
  }
  if (is.complex(x)) {
    # as.numeric() would drop the imaginary part and leave another id.
    stop(sprintf("%s must be a real number, not complex.", what), call. = FALSE)
  }
  values <- suppressWarnings(as.numeric(x))

  if (anyNA(values)) {
    stop(
      sprintf("%s cannot be missing or non-numeric.", what),
      call. = FALSE
    )
  }
  if (!all(is.finite(values))) {
    stop(sprintf("%s must be finite.", what), call. = FALSE)
  }
  if (any(values != trunc(values))) {
    stop(
      sprintf(
        "%s must be a whole number, got %s.",
        what,
        format(values[values != trunc(values)][1L], scientific = FALSE)
      ),
      call. = FALSE
    )
  }
  if (any(values < 0)) {
    stop(
      sprintf(
        "%s cannot be negative, got %s.",
        what,
        format(values[values < 0][1L], scientific = FALSE)
      ),
      call. = FALSE
    )
  }
  if (any(values > .ID_MAX)) {
    stop(
      sprintf(
        paste0(
          "%s %s is larger than %d, the largest id the R interface can ",
          "represent. Renumber the nodes to a compact range (for example ",
          "with match(ids, unique(ids))) and keep the original ids as names."
        ),
        what,
        format(values[values > .ID_MAX][1L], scientific = FALSE),
        .ID_MAX
      ),
      call. = FALSE
    )
  }

  as.integer(values)
}

# A weight given by itself, as a double. as.numeric() reads a factor as its
# level codes and a complex number as its real part: other weights than the
# ones given.
.as_weight <- function(x, what = "`weight`") {
  if (is.factor(x) || is.complex(x)) {
    stop(
      sprintf("%s must be numeric, not %s.", what, class(x)[[1L]]),
      call. = FALSE
    )
  }
  as.numeric(x)
}

# Single arguments. A generated SWIG function takes the first element of a longer
# vector and reads outside an empty one, which can end the R process. R's own
# conversions read a factor as its level codes and drop the fraction of a number.
# So a method that takes one value checks that it got one.

.require_single <- function(x, what) {
  if (length(x) != 1L) {
    stop(
      sprintf("%s must be a single value, got length %d.", what, length(x)),
      call. = FALSE
    )
  }
}

.as_id <- function(x, what) {
  .require_single(x, what)
  .as_ids(x, what)
}

.as_single_weight <- function(x, what = "`weight`") {
  if (length(x) != 1L) {
    stop(sprintf("%s must be a single number.", what), call. = FALSE)
  }
  .as_weight(x, what)
}

.as_flag <- function(x, what) {
  .require_single(x, what)
  value <- as.logical(x)
  if (is.na(value)) {
    stop(sprintf("%s must be TRUE or FALSE.", what), call. = FALSE)
  }
  value
}

# A tree level: 1 is the top modules and a negative level counts from the bottom.
.as_level <- function(x, what) {
  .require_single(x, what)
  value <- suppressWarnings(as.numeric(
    if (is.factor(x)) as.character(x) else x
  ))
  if (is.na(value) || value != trunc(value) || abs(value) > .ID_MAX) {
    stop(sprintf("%s must be a whole number.", what), call. = FALSE)
  }
  as.integer(value)
}
