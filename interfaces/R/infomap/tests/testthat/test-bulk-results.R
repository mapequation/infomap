# The result accessors read each result with one SWIG call. get_modules(),
# get_multilevel_modules(), get_names() and get_state_names() call the C++
# functions Python calls, so these tests assert the values Python gives for
# the same networks and options. get_nodes() is held to the .tree file that the
# engine writes: one row per node with its path, in the order of the tree.

tree_nodes <- function(im, level, states) {
  file <- tempfile(fileext = ".tree")
  im$write_tree(file, states = states)
  lines <- readLines(file)
  columns <- strsplit(
    sub("^# ", "", grep("^# path ", lines, value = TRUE)),
    " "
  )
  rows <- utils::read.table(text = lines, col.names = columns[[1L]])

  # A node's module on a level is the first `level` steps of its path, or all
  # of them where the branch ends above it. Modules are numbered in tree order.
  modules <- vapply(
    strsplit(rows$path, ":"),
    function(path) {
      depth <- length(path) - 1L
      depth <- if (level < 0L) depth else min(level, depth)
      paste(path[seq_len(depth)], collapse = ":")
    },
    character(1L)
  )
  rows$module_id <- match(modules, unique(modules))
  rows
}

expect_nodes_match_tree <- function(im) {
  levels <- unique(c(1L, -1L, seq_len(im$num_levels)))
  for (states in c(TRUE, FALSE)) {
    for (level in levels) {
      nodes <- im$get_nodes(level, states)
      expected <- tree_nodes(im, level, states)
      columns <- intersect(names(nodes), names(expected))
      expect_true(all(c("node_id", "module_id", "flow") %in% columns))
      # The file has six digits of the flow.
      expect_equal(nodes[columns], as.list(expected[columns]), tolerance = 1e-5)
    }
  }
  df <- as.data.frame(im)
  expect_identical(df$name, unname(im$get_names()[as.character(df$node_id)]))
}

higher_order_error <- "Cannot get modules on higher-order network without states."
higher_order_multilevel_error <-
  "Cannot get multilevel modules on higher-order network without states."

# examples/networks/ninetriangles.net
nine_triangles <- function() {
  im <- Infomap(silent = TRUE, num_trials = 1L, seed = 123L)
  links <- c(
    "1 2",
    "1 3",
    "2 3",
    "4 5",
    "4 6",
    "5 6",
    "7 8",
    "7 9",
    "8 9",
    "2 4",
    "3 7",
    "6 8",
    "10 11",
    "10 12",
    "11 12",
    "13 14",
    "13 15",
    "14 15",
    "16 17",
    "16 18",
    "17 18",
    "11 13",
    "12 16",
    "15 17",
    "19 20",
    "19 21",
    "20 21",
    "22 23",
    "22 24",
    "23 24",
    "25 26",
    "25 27",
    "26 27",
    "20 22",
    "21 25",
    "24 26",
    "5 10 0.8",
    "9 19 0.8",
    "18 23 0.8"
  )
  im$add_links(lapply(strsplit(links, " "), as.numeric))
  im
}

# examples/networks/states.net, with ASCII state names and two states unnamed.
states_net <- function() {
  net <- tempfile(fileext = ".net")
  writeLines(
    c(
      "*Vertices 5",
      "1 \"i\"",
      "2 \"j\"",
      "3 \"k\"",
      "4 \"l\"",
      "5 \"m\"",
      "*States",
      "1 1 \"a_i\"",
      "2 2 \"b_j\"",
      "3 3",
      "4 1 \"d_i\"",
      "5 4 \"e_l\"",
      "6 5",
      "*Links",
      "1 2 0.8",
      "1 3 0.8",
      "1 5 0.2",
      "1 6 0.2",
      "2 1 1",
      "2 3 1",
      "3 1 1",
      "3 2 1",
      "4 5 0.8",
      "4 6 0.8",
      "4 2 0.2",
      "4 3 0.2",
      "5 4 1",
      "5 6 1",
      "6 4 1",
      "6 5 1"
    ),
    net
  )
  im <- Infomap(silent = TRUE, num_trials = 2L, seed = 3L)
  im$read_file(net)
  im
}

test_that("modules match Python on a multilevel network", {
  im <- nine_triangles()
  im$run()
  expect_identical(im$num_levels, 3L)

  ids <- as.character(1:27)
  top <- stats::setNames(
    rep(c(5L, 3L, 4L, 2L, 1L), times = c(3L, 3L, 3L, 9L, 9L)),
    ids
  )
  bottom <- stats::setNames(rep(c(9L, 7L, 8L, 4L, 6L, 5L, 1:3), each = 3L), ids)
  expect_identical(im$get_modules(), top)
  expect_identical(im$get_modules(1L, states = TRUE), top)
  expect_identical(im$get_modules(-1L), bottom)
  expect_identical(im$modules, top)

  # One module id per module level: num_levels - 1, as the last tree level
  # holds the nodes themselves.
  multilevel <- im$get_multilevel_modules()
  expect_identical(names(multilevel), ids)
  expect_identical(
    multilevel[c("1", "10", "27")],
    list("1" = c(5L, 9L), "10" = c(2L, 4L), "27" = c(1L, 3L))
  )
  expect_identical(multilevel, Map(c, as.list(top), as.list(bottom)))
  expect_identical(im$multilevel_modules, multilevel)
  expect_nodes_match_tree(im)
})

test_that("names match Python before and after run()", {
  im <- Infomap(silent = TRUE)
  expect_length(im$get_names(), 0L)
  im$add_link(1, 2)
  im$add_node(3)
  im$set_name(1L, "A")
  # Node 7 has no links, so it is not in the tree.
  im$set_name(7L, "G")
  named <- c("1" = "A", "7" = "G")
  expect_identical(im$get_names(), named)
  expect_identical(im$get_name(7L), "G")
  expect_null(im$get_name(2L))
  expect_identical(im$get_name(2L, default = "none"), "none")

  im$run()
  expect_identical(im$get_names(), named)
  expect_identical(im$names, named)
  expect_nodes_match_tree(im)
})

test_that("results before run() match Python", {
  # Before run() the tree is the bare root, a leaf with physical id 0.
  im <- Infomap(silent = TRUE)
  im$add_links(list(c(1, 2)))
  for (states in c(TRUE, FALSE)) {
    expect_identical(
      im$get_nodes(1L, states),
      list(state_id = 0L, node_id = 0L, module_id = 1L, flow = 0)
    )
  }
  expect_identical(im$get_modules(), c("0" = 1L))
  expect_identical(im$num_levels, 0L)
  expect_identical(
    im$get_multilevel_modules(),
    structure(list(), names = character())
  )
})

test_that("a state network's results match Python", {
  im <- states_net()
  # Names are read with the network, before run().
  state_names <- c("1" = "a_i", "2" = "b_j", "4" = "d_i", "5" = "e_l")
  physical <- c("1" = "i", "2" = "j", "3" = "k", "4" = "l", "5" = "m")
  expect_identical(im$get_state_names(), state_names)
  expect_identical(im$get_names(), physical)

  im$run()
  expect_true(im$have_memory)
  ids <- as.character(1:6)
  expect_identical(
    im$get_modules(states = TRUE),
    stats::setNames(rep(1:2, each = 3L), ids)
  )
  expect_identical(
    im$get_multilevel_modules(states = TRUE),
    stats::setNames(as.list(rep(1:2, each = 3L)), ids)
  )
  expect_error(im$get_modules(), higher_order_error, fixed = TRUE)
  expect_error(im$modules, higher_order_error, fixed = TRUE)
  expect_error(
    im$get_multilevel_modules(),
    higher_order_multilevel_error,
    fixed = TRUE
  )
  expect_error(
    im$multilevel_modules,
    higher_order_multilevel_error,
    fixed = TRUE
  )
  expect_nodes_match_tree(im)

  expect_identical(im$get_state_names(), state_names)
  expect_identical(im$get_state_name(4L), "d_i")
  expect_null(im$get_state_name(3L))
  expect_identical(im$get_state_name(99L, default = "none"), "none")

  df <- as.data.frame(im)
  expected <- unname(state_names[as.character(df$state_id)])
  unnamed <- is.na(expected)
  expected[unnamed] <- unname(physical[as.character(df$node_id[unnamed])])
  expect_identical(df$state_name, expected)
})

test_that("a multilayer network's modules are keyed by state id", {
  im <- Infomap(silent = TRUE, num_trials = 2L, seed = 3L)
  for (layer in 1:2) {
    for (e in list(
      c(1, 2),
      c(2, 3),
      c(3, 1),
      c(3, 4),
      c(4, 5),
      c(5, 6),
      c(6, 4)
    )) {
      im$add_multilayer_intra_link(layer, e[1], e[2], 1.0)
    }
  }
  im$set_name(2L, "two")
  im$run()
  expect_true(im$have_memory)
  expect_error(im$get_modules(), higher_order_error, fixed = TRUE)
  states <- im$get_nodes(states = TRUE)
  expect_identical(
    im$get_modules(states = TRUE),
    stats::setNames(states$module_id, states$state_id)[
      as.character(sort(states$state_id))
    ]
  )
  expect_nodes_match_tree(im)
  expect_true("layer_id" %in% names(as.data.frame(im)))
})

test_that("cluster_infomap_multilayer() modules round-trip as a partition", {
  intra <- data.frame(
    layer = rep(1:2, each = 3L),
    node_from = rep(c(1, 2, 3), 2L),
    node_to = rep(c(2, 3, 1), 2L)
  )
  result <- cluster_infomap_multilayer(
    intra,
    num_trials = 2L,
    seed = 3L,
    silent = TRUE
  )
  expect_identical(
    names(result$modules),
    as.character(sort(result$nodes$state_id))
  )
  rescored <- cluster_infomap_multilayer(
    intra,
    initial_partition = result$modules,
    no_infomap = TRUE,
    silent = TRUE
  )
  expect_equal(rescored$codelength, result$codelength)
})

test_that("get_links returns the links as one data frame", {
  im <- Infomap(silent = TRUE)
  expect_identical(
    im$get_links(),
    data.frame(
      source = integer(),
      target = integer(),
      weight = numeric(),
      flow = numeric()
    )
  )
  im$add_links(list(c(1, 2, 2), c(2, 3, 1)))
  im$run()
  links <- im$get_links()
  expect_identical(links$source, c(1L, 2L))
  expect_identical(links$target, c(2L, 3L))
  expect_identical(links$weight, c(2, 1))
  expect_type(links$flow, "double")
})
