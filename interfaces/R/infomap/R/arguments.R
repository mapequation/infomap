# Turns the options a caller gives into the argument string of the engine, which
# checks them. OPTIONS in options.R lists the options.
#
# The engine lets the last value of an option apply, and reads the arguments of a
# run after those the instance was made with. So what is given is written also
# when it is a default: run(num_trials = 1L) takes back Infomap(num_trials = 10L).

.check_option_names <- function(options) {
  if (length(options) > sum(nzchar(names(options)))) {
    stop("Infomap options must be named, as in num_trials = 10.", call. = FALSE)
  }
  unknown <- setdiff(names(options), names(OPTIONS))
  if (length(unknown) > 0L) {
    stop(
      "Unknown infomap options: ",
      paste(unknown, collapse = ", "),
      ". See ?infomap_options for the full list.",
      call. = FALSE
    )
  }
}

# The options that are not at their default. A list from infomap_options() has
# every option, and does not tell which of them the caller gave.
.not_at_default <- function(opts) {
  is_default <- vapply(
    names(opts),
    function(name) identical(opts[[name]], OPTIONS[[name]]$default),
    logical(1L)
  )
  opts[!is_default]
}

# The options one call gives: those in `opts`, with the named arguments in
# `overrides` on top. NULL gives nothing.
.given_options <- function(opts = NULL, overrides = list()) {
  .check_option_names(opts)
  .check_option_names(overrides)
  if (all(names(OPTIONS) %in% names(overrides))) {
    # A list from infomap_options() through do.call()
    overrides <- .not_at_default(overrides)
  }
  given <- .not_at_default(as.list(opts))
  given[names(overrides)] <- overrides
  given <- Filter(Negate(is.null), given)

  for (name in intersect(
    names(REMOVED_OPTIONS),
    names(.not_at_default(given))
  )) {
    .Deprecated(package = "infomap", old = name, msg = REMOVED_OPTIONS[[name]])
  }
  if (!is.null(given$include_self_links)) {
    .Deprecated(
      new = "no_self_links",
      package = "infomap",
      old = "include_self_links",
      msg = "include_self_links is deprecated; use no_self_links = TRUE to exclude self-links."
    )
    if (!.flag_value(given$include_self_links, "include_self_links")) {
      given$no_self_links <- TRUE
    }
    given$include_self_links <- NULL
  }
  given
}

# The options in `given` as arguments. `replaced` is what the instance was made
# with, where that takes more than a later value to replace.
.render_args <- function(given, replaced = list()) {
  parts <- lapply(intersect(names(OPTIONS), names(given)), function(name) {
    .render_option(name, given[[name]], replaced[[name]])
  })
  # The engine lets --directed win over --flow-model.
  if (
    isTRUE(replaced$directed) &&
      !is.null(given$flow_model) &&
      is.null(given$directed)
  ) {
    parts <- c("--no-directed", parts)
  }
  paste(unlist(parts), collapse = " ")
}

.render_option <- function(name, value, replaced = NULL) {
  option <- OPTIONS[[name]]
  switch(
    option$kind,
    flag = ,
    no_self_links = if (.flag_value(value, name)) {
      option$flag
    } else {
      .negated(option$flag)
    },
    directed = if (.flag_value(value, name)) {
      "--directed"
    } else {
      "--no-directed --flow-model undirected"
    },
    comma_list = paste(option$flag, paste(value, collapse = ",")),
    # Level 1 is that of no -v.
    verbosity = .render_count("v", option$flag, name, value, replaced, 2L),
    fast_hierarchical = .render_count(
      "F",
      option$flag,
      name,
      value,
      replaced,
      1L
    ),
    value = paste(option$flag, .format_value(value, name))
  )
}

.negated <- function(flag) {
  sub("^--", "--no-", flag)
}

# A flag that the engine counts, as in -vv. --no- takes one back, so as many as the
# instance has go first. A level below `least` takes no flag.
.render_count <- function(letter, flag, name, value, replaced, least) {
  count <- function(level) {
    level <- .as_level(level, name)
    if (level < least) 0L else level
  }
  c(
    if (!is.null(replaced)) rep(.negated(flag), count(replaced)),
    if (count(value) > 0L) paste0("-", strrep(letter, count(value)))
  )
}

# A logical option. isTRUE() would read any other value as FALSE without a word.
.flag_value <- function(value, name) {
  if (!is.logical(value) || length(value) != 1L || is.na(value)) {
    stop(sprintf("%s must be TRUE or FALSE.", name), call. = FALSE)
  }
  value
}

.format_value <- function(value, name) {
  .require_single(value, name)
  # NA would be written as the text "NA", which is a good name to the engine. NaN is
  # NA to is.na() too, but it is a number that the engine refuses by name, as it
  # does for Python.
  if (is.na(value) && !is.nan(value)) {
    stop(sprintf("%s must not be NA.", name), call. = FALSE)
  }
  if (is.logical(value)) {
    return(if (value) "true" else "false")
  }
  if (!is.numeric(value)) {
    # A factor or a date too, as the text it is shown as
    return(.quote_arg(as.character(value)))
  }
  # Not as.integer(), which is NA above .Machine$integer.max: seed = 2^31 is fine.
  if (is.finite(value) && value == trunc(value)) {
    return(sprintf("%.0f", value))
  }
  # The shortest text that reads back as the same number. format() rounds to
  # getOption("digits").
  for (digits in 15:17) {
    text <- sprintf("%.*g", digits, value)
    if (identical(suppressWarnings(as.numeric(text)), as.numeric(value))) {
      break
    }
  }
  text
}

# Write one argument so that the engine reads it back whole. The engine splits
# its argument string at blanks outside double quotes, and reads "" inside
# quotes as one quote character.
.quote_arg <- function(text) {
  if (nzchar(text) && !grepl("[[:space:]\"]", text)) {
    return(text)
  }
  paste0("\"", gsub("\"", "\"\"", text, fixed = TRUE), "\"")
}

.join_args <- function(...) {
  paste(Filter(nzchar, c(...)), collapse = " ")
}

#' Render an Infomap options list to a CLI argument string
#'
#' This is exported for advanced use; most callers should pass options
#' directly to [Infomap()] or `Infomap$run()`.
#'
#' @section Values containing whitespace:
#' Options reach the engine as one argument string, which the engine splits
#' at blanks outside double quotes. A value that holds a blank, such as an
#' output name of two words or a path with a space, is quoted when it is
#' rendered and arrives whole. A raw `args` string is passed on as written,
#' so put double quotes around such a value there yourself. Inside quotes,
#' two double quotes in a row stand for one.
#'
#' @param args Optional raw argument string to prepend.
#' @param opts Options list from [infomap_options()] (or `NULL`). Options that
#'   are at their default are left out.
#'
#' @return A single character string of CLI arguments.
#' @export
construct_args <- function(args = NULL, opts = NULL) {
  .join_args(args, .render_args(.given_options(opts)))
}
