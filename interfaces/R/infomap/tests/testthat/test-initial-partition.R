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

test_that("initial_partition scores a partition like the same .clu file", {
  partitions <- list(
    split = c(`1` = 1, `2` = 1, `3` = 1, `4` = 2, `5` = 2, `6` = 2),
    merged = c(`1` = 1, `2` = 1, `3` = 1, `4` = 1, `5` = 1, `6` = 1),
    pairs = c(`1` = 1, `2` = 1, `3` = 2, `4` = 2, `5` = 3, `6` = 3)
  )
  for (name in names(partitions)) {
    partition <- partitions[[name]]
    im <- two_triangles(no_infomap = TRUE)
    im$initial_partition <- partition
    im$run()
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

test_that("initial_partition accepts a named vector, data frame or matrix", {
  expected <- two_triangles(no_infomap = TRUE)
  expected$initial_partition <- c(
    `1` = 1,
    `2` = 1,
    `3` = 1,
    `4` = 2,
    `5` = 2,
    `6` = 2
  )
  expected$run()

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
    im$initial_partition <- inputs[[name]]
    expect_identical(
      im$initial_partition,
      c(`1` = 1L, `2` = 1L, `3` = 1L, `4` = 2L, `5` = 2L, `6` = 2L),
      info = name
    )
    im$run()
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

test_that("initial_partition is kept between runs and run() uses one for one run", {
  split <- c(`1` = 1, `2` = 1, `3` = 1, `4` = 2, `5` = 2, `6` = 2)
  merged <- c(`1` = 1, `2` = 1, `3` = 1, `4` = 1, `5` = 1, `6` = 1)

  im <- two_triangles()
  expect_null(im$initial_partition)
  im$run(no_infomap = TRUE)
  one_level <- im$codelength

  im$initial_partition <- split
  im$run(no_infomap = TRUE)
  split_codelength <- im$codelength
  expect_lt(split_codelength, one_level)
  im$run(no_infomap = TRUE)
  expect_equal(im$codelength, split_codelength)

  im$initial_partition <- NULL
  expect_null(im$initial_partition)
  im$run(no_infomap = TRUE)
  expect_equal(im$codelength, one_level)

  im$run(no_infomap = TRUE, initial_partition = split)
  expect_equal(im$codelength, split_codelength)
  expect_null(im$initial_partition)
  im$run(no_infomap = TRUE)
  expect_equal(im$codelength, one_level)

  im$initial_partition <- merged
  im$run(no_infomap = TRUE, initial_partition = split)
  expect_equal(im$codelength, split_codelength)
  expect_identical(names(im$initial_partition), names(merged))
  expect_identical(unname(im$initial_partition), rep(1L, 6L))
})

test_that("a multilayer initial_partition is keyed by layer and node", {
  optimized <- two_layers(two_level = TRUE, num_trials = 3, seed = 1)
  optimized$run()
  table <- as.data.frame(optimized)

  im <- two_layers(no_infomap = TRUE)
  im$initial_partition <- table
  expect_identical(
    names(im$initial_partition),
    c("layer_id", "node_id", "module_id")
  )
  im$run()
  expect_equal(im$codelength, optimized$codelength)

  positional <- as.matrix(table[c("layer_id", "node_id", "module_id")])
  colnames(positional) <- NULL
  im2 <- two_layers(no_infomap = TRUE)
  im2$run(initial_partition = positional)
  expect_equal(im2$codelength, optimized$codelength)
})

test_that("an invalid initial_partition is rejected and leaves the field unchanged", {
  split <- c(`1` = 1, `2` = 1, `3` = 1, `4` = 2, `5` = 2, `6` = 2)
  im <- two_triangles()
  im$initial_partition <- split

  expect_error(im$initial_partition <- c(1, 1, 2), "named by node id")
  expect_error(im$initial_partition <- list(`1` = 1), "named by node id")
  expect_error(
    im$initial_partition <- c(a = 1),
    "node id cannot be missing or non-numeric"
  )
  expect_error(
    im$initial_partition <- c(`1` = -1),
    "module id cannot be negative"
  )
  expect_error(
    im$initial_partition <- matrix(1, nrow = 2, ncol = 4),
    "needs columns node_id and module_id"
  )
  expect_error(
    im$run(no_infomap = TRUE, initial_partition = c(1, 2)),
    "named by node id"
  )
  expect_identical(im$initial_partition, vapply(split, as.integer, 1L))
})

test_that("a node listed twice gets the module of its last row", {
  repeated <- c(`1` = 1, `2` = 1, `3` = 1, `3` = 2, `4` = 2, `5` = 2, `6` = 2)
  last_wins <- c(`1` = 1, `2` = 1, `3` = 2, `4` = 2, `5` = 2, `6` = 2)

  im <- two_triangles(no_infomap = TRUE)
  im$initial_partition <- repeated
  expect_identical(names(im$initial_partition), names(repeated))
  im$run()
  expect_equal(im$codelength, codelength_from_clu(last_wins))
  expect_equal(im$codelength, codelength_from_clu(repeated))
})
