test_that("add_igraph imports edges from an igraph graph", {
  skip_if_not_installed("igraph")

  g <- igraph::make_graph(
    c(1, 2, 1, 3, 2, 3, 4, 5, 4, 6, 5, 6),
    directed = FALSE
  )

  im <- Infomap(silent = TRUE, num_trials = 5)
  mapping <- im$add_igraph(g)
  im$run()

  expect_equal(names(mapping), as.character(seq_len(igraph::vcount(g))))
  expect_equal(unname(mapping), as.character(seq_len(igraph::vcount(g))))
  expect_equal(im$num_top_modules, 2L)
  expect_true(im$num_links >= 6L)
  expect_setequal(names(im$modules), as.character(seq_len(igraph::vcount(g))))
  expect_setequal(as.data.frame(im)$node_id, seq_len(igraph::vcount(g)))
})

test_that("add_igraph normalizes igraph weight inputs", {
  skip_if_not_installed("igraph")

  g <- igraph::make_graph(c(1, 2, 2, 3, 3, 1), directed = FALSE)
  igraph::E(g)$weight <- c(2, 3, 4)

  default_weight <- Infomap(silent = TRUE)
  expect_silent(default_weight$add_igraph(g, weight = NULL))

  ignored_weight <- Infomap(silent = TRUE)
  expect_silent(ignored_weight$add_igraph(g, weight = FALSE))

  no_weight <- igraph::delete_edge_attr(g, "weight")
  missing_weight <- Infomap(silent = TRUE)
  expect_silent(missing_weight$add_igraph(no_weight, weight = NULL))
  expect_silent(missing_weight$run())
})

test_that("add_igraph rejects invalid igraph weights", {
  skip_if_not_installed("igraph")

  non_numeric <- igraph::make_graph(c(1, 2, 2, 3), directed = FALSE)
  igraph::E(non_numeric)$weight <- c("a", "b")
  expect_error(
    Infomap(silent = TRUE)$add_igraph(non_numeric),
    "weight.*numeric"
  )

  missing <- igraph::make_graph(c(1, 2, 2, 3), directed = FALSE)
  igraph::E(missing)$weight <- c(1, NA)
  expect_error(
    Infomap(silent = TRUE)$add_igraph(missing),
    "weight.*missing"
  )
})

test_that("as_communities aligns membership with igraph vertex ids", {
  skip_if_not_installed("igraph")

  g <- igraph::make_graph(
    c(1, 2, 1, 3, 2, 3, 4, 5, 4, 6, 5, 6),
    directed = FALSE
  )

  im <- Infomap(silent = TRUE, num_trials = 5)
  im$add_igraph(g)
  im$run()

  communities <- im$as_communities(g)
  expect_s3_class(communities, "communities")
  expect_length(igraph::membership(communities), igraph::vcount(g))
  expect_false(anyNA(igraph::membership(communities)))
})

test_that("as_communities rejects graphs that do not match imported igraph vertices", {
  skip_if_not_installed("igraph")

  g <- igraph::make_graph(c(1, 2, 2, 3, 3, 1), directed = FALSE)
  other <- igraph::make_graph(c(1, 2, 2, 3, 3, 4), directed = FALSE)

  im <- Infomap(silent = TRUE)
  im$add_igraph(g)
  im$run()

  expect_error(
    im$as_communities(other),
    "same igraph graph"
  )
})

test_that("add_igraph preserves per-state names for state networks", {
  skip_if_not_installed("igraph")

  g <- igraph::make_graph(c(1, 2, 2, 1), directed = TRUE)
  igraph::V(g)$name <- c("state-a", "state-b")
  igraph::V(g)$phys_id <- c("alpha", "beta")

  im <- Infomap(silent = TRUE)
  im$add_igraph(g)

  expect_equal(im$get_state_name(1L), "state-a")
  expect_equal(im$get_state_name(2L), "state-b")
})

test_that("add_igraph does not synthesize state names when vertices are unnamed", {
  skip_if_not_installed("igraph")

  g <- igraph::make_graph(c(1, 2, 2, 1), directed = TRUE)
  igraph::V(g)$phys_id <- c("alpha", "beta")

  im <- Infomap(silent = TRUE)
  im$add_igraph(g)

  expect_null(im$get_state_name(1L))
  expect_null(im$get_state_name(2L))
})

test_that("an explicitly named igraph weight attribute must exist", {
  skip_if_not_installed("igraph")

  g <- igraph::make_graph(c(1, 2, 2, 3, 3, 1), directed = FALSE)
  igraph::E(g)$strength <- c(2, 3, 4)

  expect_error(
    Infomap(silent = TRUE)$add_igraph(g, weight = "Strength"),
    "Strength.*not found"
  )
  expect_error(
    cluster_infomap(g, e.weights = "Strength", silent = TRUE),
    "Strength.*not found"
  )
  expect_error(
    cluster_infomap(g, weight = "weight", silent = TRUE),
    "weight.*not found"
  )
  # The default still falls back to unit weights without a "weight" attribute.
  im <- Infomap(silent = TRUE)
  expect_silent(im$add_igraph(g))
  expect_equal(im$get_links()$weight, c(1, 1, 1))
})

test_that("igraph edge weights reach the engine", {
  skip_if_not_installed("igraph")

  g <- igraph::make_graph(c(1, 2, 2, 3, 3, 1), directed = FALSE)
  igraph::E(g)$weight <- c(2, 3, 4)
  igraph::E(g)$strength <- c(5, 6, 7)
  sorted_weights <- function(im) {
    links <- im$get_links()
    links$weight[order(links$source, links$target)]
  }

  im <- Infomap(silent = TRUE)
  im$add_igraph(g)
  expect_equal(sorted_weights(im), c(2, 4, 3))

  im <- Infomap(silent = TRUE)
  im$add_igraph(g, weight = "strength")
  expect_equal(sorted_weights(im), c(5, 7, 6))

  im <- Infomap(silent = TRUE)
  im$add_igraph(g, weight = FALSE)
  expect_equal(sorted_weights(im), c(1, 1, 1))

  weighted <- igraph::make_graph(
    c(1, 2, 2, 3, 3, 1, 3, 4, 4, 5, 5, 6, 6, 4),
    directed = FALSE
  )
  strength <- c(5, 5, 5, 0.1, 5, 5, 5)
  igraph::E(weighted)$strength <- strength
  edges <- igraph::as_edgelist(weighted, names = FALSE)
  baseline <- Infomap(silent = TRUE, seed = 1L)
  baseline$add_links(cbind(edges, strength))
  baseline$run()

  by_name <- cluster_infomap(
    weighted,
    e.weights = "strength",
    silent = TRUE,
    seed = 1L
  )
  by_vector <- cluster_infomap(
    weighted,
    e.weights = strength,
    silent = TRUE,
    seed = 1L
  )
  expect_equal(by_name$codelength, baseline$codelength)
  expect_equal(by_vector$codelength, baseline$codelength)
})

test_that("add_igraph takes a vector with the weight of each edge", {
  skip_if_not_installed("igraph")
  g <- igraph::make_graph(c(1, 2, 2, 3, 3, 1), directed = FALSE)
  named <- Infomap(silent = TRUE)
  named$add_igraph(igraph::set_edge_attr(g, "weight", value = c(1, 2, 3)))
  given <- Infomap(silent = TRUE)
  given$add_igraph(g, weight = c(1, 2, 3))
  expect_equal(given$get_links(), named$get_links())

  im <- Infomap(silent = TRUE)
  expect_error(im$add_igraph(g, weight = c(1, 2)), "one value per edge")
  expect_error(im$add_igraph(g, weight = c(1, NA, 2)), "missing values")
})
