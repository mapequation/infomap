test_that("default options render to an empty CLI string", {
  expect_equal(construct_args(NULL, infomap_options()), "")
})

test_that("explicit args are preserved when no options are set", {
  expect_equal(construct_args("--two-level"), "--two-level")
})

test_that("non-default values are rendered", {
  opts <- infomap_options(seed = 42L, num_trials = 5L, silent = TRUE)
  rendered <- construct_args(NULL, opts)
  expect_match(rendered, "--seed 42")
  expect_match(rendered, "--num-trials 5")
  expect_match(rendered, "--silent")
})

test_that("default values are skipped (not rendered)", {
  rendered <- construct_args(NULL, infomap_options(seed = 123L))
  expect_false(grepl("--seed", rendered))
  rendered <- construct_args(
    NULL,
    infomap_options(teleportation_probability = 0.15)
  )
  expect_false(grepl("--teleportation-probability", rendered))
})

test_that("directed flag renders correctly", {
  expect_match(
    construct_args(NULL, infomap_options(directed = TRUE)),
    "--directed"
  )
  expect_match(
    construct_args(NULL, infomap_options(directed = FALSE)),
    "--flow-model undirected"
  )
  expect_false(grepl(
    "--directed|--flow-model",
    construct_args(NULL, infomap_options(directed = NULL))
  ))
})

test_that("verbosity_level renders -vv style flag", {
  expect_match(
    construct_args(NULL, infomap_options(verbosity_level = 2L)),
    "-vv"
  )
  expect_match(
    construct_args(NULL, infomap_options(verbosity_level = 3L)),
    "-vvv"
  )
  expect_false(grepl(
    "-vv",
    construct_args(NULL, infomap_options(verbosity_level = 1L))
  ))
})

test_that("output sequence renders comma-separated", {
  rendered <- construct_args(NULL, infomap_options(output = c("clu", "tree")))
  expect_match(rendered, "--output clu,tree")
})

test_that("fast_hierarchical_solution renders -F repetition", {
  expect_match(
    construct_args(NULL, infomap_options(fast_hierarchical_solution = 2L)),
    "-FF"
  )
  expect_match(
    construct_args(NULL, infomap_options(fast_hierarchical_solution = 3L)),
    "-FFF"
  )
})

test_that("multilayer_relax_limit defaults to NULL and is not rendered", {
  rendered <- construct_args(NULL, infomap_options())
  expect_false(grepl("--multilayer-relax-limit", rendered))
})

test_that("explicit multilayer_relax_limit = -1L is rendered", {
  rendered <- construct_args(
    NULL,
    infomap_options(multilayer_relax_limit = -1L)
  )
  expect_match(rendered, "--multilayer-relax-limit -1")
})

test_that("variable_markov_min_scale renders when non-default", {
  rendered <- construct_args(
    NULL,
    infomap_options(variable_markov_min_scale = 0.5)
  )
  expect_match(rendered, "--variable-markov-min-scale 0.5")
})

test_that("construct_args returns no leading whitespace", {
  rendered <- construct_args(NULL, infomap_options(silent = TRUE))
  expect_false(grepl("^\\s", rendered))
})

# The engine splits its argument string at blanks outside double quotes, so a
# value with a blank in it is quoted when it is rendered and stays one value.
test_that("a string value with a blank is quoted when rendered", {
  expect_match(
    construct_args(NULL, infomap_options(out_name = "my run")),
    "--out-name \"my run\"",
    fixed = TRUE
  )
  expect_match(
    construct_args(NULL, infomap_options(cluster_data = "a b.clu")),
    "--cluster-data \"a b.clu\"",
    fixed = TRUE
  )
  expect_match(
    construct_args(NULL, infomap_options(meta_data = "meta data.txt")),
    "--meta-data \"meta data.txt\"",
    fixed = TRUE
  )
})

test_that("a double quote in a string value is doubled when rendered", {
  expect_match(
    construct_args(NULL, infomap_options(out_name = "say \"hi\"")),
    "--out-name \"say \"\"hi\"\"\"",
    fixed = TRUE
  )
})

# The quoting runs on the rendered text, not on is.character(value), so a value
# that is not a character vector but renders with a blank is quoted too. A
# factor is the likely one (values arriving from a data.frame column); a POSIXct
# is the one nobody would think to enumerate.
test_that("a blank is quoted whatever type produced it", {
  expect_match(
    construct_args(NULL, infomap_options(out_name = factor("my run"))),
    "--out-name \"my run\"",
    fixed = TRUE
  )
  expect_match(
    construct_args(
      NULL,
      infomap_options(
        out_name = as.POSIXct("2026-07-26 08:30:00", tz = "UTC")
      )
    ),
    "--out-name \"2026-07-26 08:30:00\"",
    fixed = TRUE
  )
  expect_match(
    construct_args(NULL, infomap_options(out_name = as.Date("2026-07-26"))),
    "--out-name 2026-07-26",
    fixed = TRUE
  )
})

test_that("values without blanks are rendered as they are", {
  rendered <- construct_args(
    NULL,
    infomap_options(out_name = "my-run", cluster_data = "seed.clu")
  )
  expect_match(rendered, "--out-name my-run")
  expect_match(rendered, "--cluster-data seed.clu")
})

# format() honours getOption("digits"), which is 7 by default, so a fractional
# option reached the engine rounded: markov_time = 1/7 rendered as 0.1428571, a
# different parameter than the one requested and a different codelength than
# Python reports for the same input.
test_that("fractional values render with full round-trip precision", {
  # 1/7 needs all 17 significant digits, and C runtimes disagree on the last
  # one: glibc, macOS and mingw-gcc render the 1/7 double as
  # 0.14285714285714285, the clang-aarch64 toolchain behind R on Windows
  # arm64 as ...284. Both read back as the identical double, so assert the
  # 16-digit prefix and the round-trip rather than one runtime's digits.
  rendered <- construct_args(NULL, infomap_options(markov_time = 1 / 7))
  expect_match(rendered, "--markov-time 0.1428571428571428", fixed = TRUE)
  expect_identical(as.numeric(sub("^.*--markov-time ", "", rendered)), 1 / 7)

  rendered <- construct_args(
    NULL,
    infomap_options(markov_time = 1.2345678901234)
  )
  expect_match(rendered, "--markov-time 1.2345678901234", fixed = TRUE)

  # Round-tripping is the contract, not maximal digits: a value that is exactly
  # representable must not grow a tail of noise.
  rendered <- construct_args(
    NULL,
    infomap_options(teleportation_probability = 0.2)
  )
  expect_match(rendered, "--teleportation-probability 0.2", fixed = TRUE)
})

test_that("rendered numerics read back as the value that was requested", {
  for (value in c(1 / 7, 1 / 3, 0.15, 1e-9, 1.2345678901234)) {
    rendered <- construct_args(NULL, infomap_options(markov_time = value))
    text <- sub("^.*--markov-time ", "", rendered)
    expect_identical(as.numeric(text), value)
  }
})

# as.integer() returns NA above INT_MAX, so `value == as.integer(value)` was NA
# and `if (NA)` raised "missing value where TRUE/FALSE needed" for values the CLI
# accepts: the affected options are unsigned int in C++.
test_that("integer values above INT_MAX render instead of erroring", {
  expect_match(
    construct_args(NULL, infomap_options(seed = 2^31)),
    "--seed 2147483648",
    fixed = TRUE
  )
  expect_match(
    construct_args(NULL, infomap_options(seed = 2^32 - 1)),
    "--seed 4294967295",
    fixed = TRUE
  )
  # No scientific notation and no decimal point for whole values.
  expect_match(
    construct_args(NULL, infomap_options(seed = 3e9)),
    "--seed 3000000000",
    fixed = TRUE
  )
})

# Shape mistakes used to fail in two unhelpful ways: a length > 1 value hit R's
# "the condition has length > 1" from inside the renderer, and an NA passed every
# check silently -- grepl() returns FALSE for NA_character_, not NA -- so the
# literal string "NA" was rendered into the argument string for the engine to
# parse as a name or a number.
test_that("a non-scalar option value is refused, naming the option", {
  expect_error(
    construct_args(NULL, infomap_options(out_name = c("a", "b"))),
    "out_name must be a single value, got length 2"
  )
  expect_error(
    construct_args(NULL, infomap_options(markov_time = c(1.5, 2.5))),
    "markov_time must be a single value, got length 2"
  )
})

# is.na() is TRUE for NaN as well, but they are not the same mistake: NA is R's
# missing marker with no counterpart in the Python or JS bindings, while NaN is a
# number those bindings also hand to the engine. Rejecting NaN here would make R
# stricter than its siblings for no reason a caller could predict.
test_that("NaN is left to the engine, which rejects it by name", {
  rendered <- construct_args(NULL, infomap_options(markov_time = NaN))
  expect_match(rendered, "--markov-time NaN", fixed = TRUE)
})

test_that("an NA option value is refused rather than rendered as \"NA\"", {
  expect_error(
    construct_args(NULL, infomap_options(out_name = NA_character_)),
    "out_name must not be NA"
  )
  expect_error(
    construct_args(NULL, infomap_options(markov_time = NA_real_)),
    "markov_time must not be NA"
  )
  expect_error(
    construct_args(NULL, infomap_options(seed = NA_integer_)),
    "seed must not be NA"
  )
})

test_that("the comma-list output option still accepts a vector", {
  # output is joined before it reaches format_value, so the scalar requirement
  # must not reach it.
  expect_match(
    construct_args(NULL, infomap_options(output = c("clu", "tree"))),
    "--output clu,tree",
    fixed = TRUE
  )
})

test_that("logical options reject values that are not TRUE or FALSE", {
  expect_error(
    construct_args(NULL, infomap_options(directed = 1)),
    "directed must be TRUE or FALSE"
  )
  expect_error(
    construct_args(NULL, infomap_options(directed = NA)),
    "directed must be TRUE or FALSE"
  )
  expect_error(
    construct_args(NULL, infomap_options(two_level = 1)),
    "two_level must be TRUE or FALSE"
  )
  expect_error(
    construct_args(NULL, infomap_options(two_level = c(TRUE, TRUE))),
    "two_level must be TRUE or FALSE"
  )
  expect_error(
    construct_args(NULL, infomap_options(no_self_links = "yes")),
    "no_self_links must be TRUE or FALSE"
  )
  expect_error(
    Infomap(directed = 1, silent = TRUE),
    "directed must be TRUE or FALSE"
  )

  expect_equal(
    construct_args(NULL, infomap_options(two_level = TRUE)),
    "--two-level"
  )
  expect_equal(construct_args(NULL, infomap_options(two_level = FALSE)), "")
  expect_equal(
    construct_args(NULL, infomap_options(no_self_links = TRUE)),
    "--no-self-links"
  )
})

# The engine reads the arguments of a run after those of the constructor.
two_triangles <- function(...) {
  im <- Infomap(...)
  im$add_links(list(
    c(1, 2),
    c(2, 3),
    c(3, 1),
    c(3, 4),
    c(4, 5),
    c(5, 6),
    c(6, 4)
  ))
  im
}

test_that("what is given to run() replaces what the instance was made with", {
  directed <- two_triangles(silent = TRUE, directed = TRUE)
  directed$run()
  undirected <- two_triangles(silent = TRUE, directed = FALSE)
  undirected$run()
  expect_false(isTRUE(all.equal(directed$codelength, undirected$codelength)))

  directed$run(directed = FALSE)
  expect_equal(directed$codelength, undirected$codelength)
  directed$run(flow_model = "undirected")
  expect_equal(directed$codelength, undirected$codelength)
  directed$run()
  expect_false(isTRUE(all.equal(directed$codelength, undirected$codelength)))

  im <- two_triangles(silent = TRUE, num_trials = 3L)
  im$run(num_trials = 1L)
  expect_length(im$codelengths, 1L)
  im$run()
  expect_length(im$codelengths, 3L)

  im <- two_triangles(silent = TRUE, no_infomap = TRUE)
  im$run(no_infomap = FALSE)
  expect_equal(im$num_top_modules, 2L)
})

test_that("run() can turn the log on and down again", {
  log_of <- function(made_with, run_with) {
    im <- do.call(two_triangles, made_with)
    log <- capture.output(do.call(im$run, run_with))
    # The line with the arguments is left out when there are none.
    sum(!grepl("^- Options", log))
  }
  expect_equal(log_of(list(silent = TRUE), list()), 0L)
  expect_gt(log_of(list(silent = TRUE), list(silent = FALSE)), 0L)
  expect_equal(log_of(list(), list(silent = TRUE)), 0L)

  level <- function(level) {
    log_of(list(silent = FALSE), list(verbosity_level = level))
  }
  expect_gt(level(3L), level(1L))
  for (wanted in 1:3) {
    for (made_with in 1:3) {
      expect_equal(
        log_of(
          list(verbosity_level = made_with),
          list(verbosity_level = wanted)
        ),
        level(wanted)
      )
    }
  }
})

test_that("options given to the constructor replace those in its args", {
  im <- two_triangles("--num-trials 3", silent = TRUE, num_trials = 1L)
  im$run()
  expect_length(im$codelengths, 1L)
})

test_that("options in opts that are at their default replace nothing", {
  im <- two_triangles(silent = TRUE, num_trials = 3L)
  im$run(opts = infomap_options(markov_time = 2))
  expect_length(im$codelengths, 3L)
  # The same list through do.call()
  do.call(im$run, infomap_options(markov_time = 2))
  expect_length(im$codelengths, 3L)
  im$run(opts = infomap_options(markov_time = 2), num_trials = 1L)
  expect_length(im$codelengths, 1L)
})

test_that("NULL leaves an option as it is", {
  im <- two_triangles(silent = TRUE, num_trials = 3L)
  im$run(num_trials = NULL, directed = NULL)
  expect_length(im$codelengths, 3L)
  expect_named(infomap_options(num_trials = NULL), names(infomap_options()))
})

test_that("each option can be given at its default", {
  defaults <- Filter(Negate(is.null), infomap_options())
  reference <- two_triangles(silent = TRUE)
  reference$run()
  # Announced as leaving the package, and it only prints
  for (name in setdiff(names(defaults), "print_config_fingerprint")) {
    im <- two_triangles()
    given <- utils::modifyList(list(silent = TRUE), defaults[name])
    capture.output(do.call(im$run, given))
    expect_equal(im$codelength, reference$codelength, info = name)
    expect_equal(im$modules, reference$modules, info = name)
  }
})

test_that("an opts list with a name that is not an option is refused", {
  opts <- infomap_options()
  opts$num_trails <- 10
  expect_error(Infomap(opts = opts), "Unknown infomap options: num_trails")
})
