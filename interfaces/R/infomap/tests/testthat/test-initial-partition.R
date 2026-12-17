two_triangles <- function(...) {
  im <- Infomap(silent = TRUE, ...)
  im$add_links(list(
    c(1, 2),
    c(1, 3),
    c(2, 3),
    c(3, 4),
    c(4, 5),
    c(4, 6),
    c(5, 6)
  ))
  im
}

two_layers <- function(...) {
  im <- Infomap(silent = TRUE, ...)
  links <- list(c(1, 2), c(1, 3), c(2, 3), c(3, 4), c(4, 5), c(4, 6), c(5, 6))
  for (layer in 1:2) {
    for (e in links) {
      im$add_multilayer_intra_link(layer, e[1], e[2], 1.0)
    }
  }
  for (n in 1:6) {
    im$add_multilayer_inter_link(1, n, 2, 0.5)
  }
  im
}

# Same grouping of nodes, whatever the module labels.
same_grouping <- function(a, b) {
  pairs <- length(unique(paste(a, b)))
  pairs == length(unique(a)) && pairs == length(unique(b))
}

codelength_from_clu <- function(partition) {
  clu <- tempfile(fileext = ".clu")
  on.exit(unlink(clu), add = TRUE)
  writeLines(c("# node_id module", paste(names(partition), partition)), clu)
  im <- two_triangles(no_infomap = TRUE, cluster_data = clu)
  im$run()
  im$codelength
}


# The two_triangles() network as an edge list for cluster_infomap().
triangle_edges <- data.frame(
  source = c(1, 1, 2, 3, 4, 4, 5),
  target = c(2, 3, 3, 4, 5, 6, 6)
)

split <- c(`1` = 1, `2` = 1, `3` = 1, `4` = 2, `5` = 2, `6` = 2)

test_that("run() scores an initial_partition like the same .clu file", {
  partitions <- list(
    split = split,
    merged = c(`1` = 1, `2` = 1, `3` = 1, `4` = 1, `5` = 1, `6` = 1),
    pairs = c(`1` = 1, `2` = 1, `3` = 2, `4` = 2, `5` = 3, `6` = 3)
  )
  for (name in names(partitions)) {
    partition <- partitions[[name]]
    im <- two_triangles(no_infomap = TRUE)
    im$run(initial_partition = partition)
    expect_equal(
      im$codelength,
      codelength_from_clu(partition),
      info = name
    )
    expect_true(
      same_grouping(im$get_modules()[names(partition)], partition),
      info = name
    )
  }
})

test_that("run() takes a named vector, data frame or matrix", {
  expected <- two_triangles(no_infomap = TRUE)
  expected$run(initial_partition = split)

  inputs <- list(
    named_columns = data.frame(
      module_id = c(1, 1, 1, 2, 2, 2),
      node_id = 1:6
    ),
    positional_columns = data.frame(
      species = 1:6,
      module = c(1, 1, 1, 2, 2, 2)
    ),
    matrix = cbind(1:6, c(1, 1, 1, 2, 2, 2))
  )
  for (name in names(inputs)) {
    im <- two_triangles(no_infomap = TRUE)
    im$run(initial_partition = inputs[[name]])
    expect_equal(im$codelength, expected$codelength, info = name)
  }
})

test_that("get_modules() and as.data.frame() round-trip as initial_partition", {
  optimized <- two_triangles(two_level = TRUE, num_trials = 3, seed = 1)
  optimized$run()

  from_modules <- two_triangles(no_infomap = TRUE)
  from_modules$run(initial_partition = optimized$get_modules())
  expect_equal(from_modules$codelength, optimized$codelength)

  from_table <- two_triangles(no_infomap = TRUE)
  from_table$run(initial_partition = as.data.frame(optimized))
  expect_equal(from_table$codelength, optimized$codelength)
})

test_that("run() uses an initial_partition for that run only", {
  im <- two_triangles()
  im$run(no_infomap = TRUE)
  one_level <- im$codelength

  im$run(no_infomap = TRUE, initial_partition = split)
  expect_lt(im$codelength, one_level)
  expect_length(im$swig$getInitialPartitionNodeIds(), 0L)

  im$run(no_infomap = TRUE)
  expect_equal(im$codelength, one_level)
  expect_false("initial_partition" %in% names(im))
})

test_that("a multilayer initial_partition is keyed by layer and node", {
  optimized <- two_layers(two_level = TRUE, num_trials = 3, seed = 1)
  optimized$run()
  table <- as.data.frame(optimized)

  im <- two_layers(no_infomap = TRUE)
  im$run(initial_partition = table)
  expect_equal(im$codelength, optimized$codelength)

  positional <- as.matrix(table[c("layer_id", "node_id", "module_id")])
  colnames(positional) <- NULL
  im2 <- two_layers(no_infomap = TRUE)
  im2$run(initial_partition = positional)
  expect_equal(im2$codelength, optimized$codelength)
})

test_that("an invalid initial_partition is rejected before the run", {
  im <- two_triangles(no_infomap = TRUE)
  im$run()
  one_level <- im$codelength

  expect_error(im$run(initial_partition = c(1, 1, 2)), "named by node id")
  expect_error(im$run(initial_partition = list(`1` = 1)), "named by node id")
  expect_error(
    im$run(initial_partition = c(a = 1)),
    "node id cannot be missing or non-numeric"
  )
  expect_error(
    im$run(initial_partition = c(`1` = -1)),
    "module id cannot be negative"
  )
  expect_error(
    im$run(initial_partition = matrix(1, nrow = 2, ncol = 4)),
    "needs columns node_id and module_id"
  )
  expect_length(im$swig$getInitialPartitionNodeIds(), 0L)
  im$run()
  expect_equal(im$codelength, one_level)
})

test_that("a node listed twice gets the module of its last row", {
  repeated <- c(`1` = 1, `2` = 1, `3` = 1, `3` = 2, `4` = 2, `5` = 2, `6` = 2)
  last_wins <- c(`1` = 1, `2` = 1, `3` = 2, `4` = 2, `5` = 2, `6` = 2)

  im <- two_triangles(no_infomap = TRUE)
  im$run(initial_partition = repeated)
  expect_equal(im$codelength, codelength_from_clu(last_wins))
  expect_equal(im$codelength, codelength_from_clu(repeated))
})

test_that("cluster_infomap() scores a partition; its modules round-trip", {
  scored <- cluster_infomap(
    triangle_edges,
    initial_partition = split,
    no_infomap = TRUE,
    silent = TRUE
  )
  expect_equal(scored$codelength, codelength_from_clu(split))

  optimized <- cluster_infomap(
    triangle_edges,
    two_level = TRUE,
    num_trials = 3,
    seed = 1,
    silent = TRUE
  )
  for (form in list(optimized$modules, optimized$nodes)) {
    rescored <- cluster_infomap(
      triangle_edges,
      initial_partition = form,
      no_infomap = TRUE,
      silent = TRUE
    )
    expect_equal(rescored$codelength, optimized$codelength)
  }
})

test_that("cluster_infomap() keys an igraph graph by vertex name", {
  skip_if_not_installed("igraph")
  # Numeric labels, as graph_from_data_frame() makes them: vertex 2 is named
  # "3", so the key "3" must mean that vertex, not vertex id 3.
  labels <- c(10, 3, 4, 7, 5, 6)
  labelled <- data.frame(
    source = labels[triangle_edges$source],
    target = labels[triangle_edges$target]
  )
  graph <- igraph::graph_from_data_frame(labelled, directed = FALSE)
  expect_identical(igraph::V(graph)$name, as.character(labels))
  by_name <- stats::setNames(unname(split), as.character(labels))
  expected <- codelength_from_clu(split)

  score <- function(partition) {
    cluster_infomap(
      graph,
      initial_partition = partition,
      no_infomap = TRUE,
      silent = TRUE
    )
  }
  communities <- igraph::make_clusters(graph, membership = unname(split))
  forms <- list(
    named = by_name,
    reordered = rev(by_name),
    membership = igraph::membership(communities),
    communities = communities,
    unnamed = unname(split)
  )
  for (name in names(forms)) {
    expect_equal(score(forms[[name]])$codelength, expected, info = name)
  }
  # The same labels as node ids of an edge list give the same codelength.
  expect_equal(
    cluster_infomap(
      labelled,
      initial_partition = by_name,
      no_infomap = TRUE,
      silent = TRUE
    )$codelength,
    expected
  )

  optimized <- cluster_infomap(graph, two_level = TRUE, seed = 1, silent = TRUE)
  expect_setequal(names(optimized$modules), as.character(labels))
  expect_equal(
    score(optimized$modules)$codelength,
    optimized$codelength
  )

  expect_error(
    score(c(`99` = 1, `3` = 1)),
    "vertices the graph does not have: 99\\."
  )
  expect_error(score(c(1, 2)), "the graph has 6 vertices, but it has 2 values")
})

test_that("cluster_infomap() keys an igraph graph without names by vertex id", {
  skip_if_not_installed("igraph")
  graph <- igraph::make_graph(
    c(rbind(triangle_edges$source, triangle_edges$target)),
    directed = FALSE
  )
  expected <- codelength_from_clu(split)
  for (form in list(split, unname(split))) {
    scored <- cluster_infomap(
      graph,
      initial_partition = form,
      no_infomap = TRUE,
      silent = TRUE
    )
    expect_equal(scored$codelength, expected)
  }
  expect_setequal(names(scored$modules), as.character(1:6))
})

test_that("cluster_infomap_multilayer() takes an initial_partition table", {
  intra <- data.frame(
    layer = rep(1:2, each = 7),
    node_from = rep(triangle_edges$source, 2),
    node_to = rep(triangle_edges$target, 2)
  )
  optimized <- cluster_infomap_multilayer(
    intra,
    two_level = TRUE,
    num_trials = 3,
    seed = 1,
    silent = TRUE
  )
  rescored <- cluster_infomap_multilayer(
    intra,
    initial_partition = optimized$nodes,
    no_infomap = TRUE,
    silent = TRUE
  )
  expect_equal(rescored$codelength, optimized$codelength)
})
