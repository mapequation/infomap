test_that("--directed flag is rendered when directed = TRUE", {
  rendered <- construct_args(NULL, infomap_options(directed = TRUE))
  expect_match(rendered, "--directed")

  rendered_undirected <- construct_args(NULL, infomap_options(directed = FALSE))
  expect_match(rendered_undirected, "--flow-model undirected")
})

test_that("directed and undirected runs produce different codelengths", {
  build <- function(directed) {
    im <- Infomap(silent = TRUE, num_trials = 5, directed = directed)
    im$add_link(1, 2)
    im$add_link(2, 3)
    im$add_link(3, 1)
    im$add_link(1, 4)
    im$add_link(4, 5)
    im$add_link(5, 4)
    im$run()
    im$codelength
  }
  expect_false(isTRUE(all.equal(build(TRUE), build(FALSE))))
})

# Directed and undirected flow give clearly different codelengths on this
# graph (1.77 vs 2.32 bits), so comparing against explicit runs shows which
# flow model each path actually used. Asserting only num_top_modules > 0
# passed whether or not the directed flag reached the engine.
directed_igraph_codelength <- function(args = NULL, ...) {
  g <- igraph::make_graph(
    c(1, 2, 2, 3, 3, 1, 3, 4, 4, 5, 5, 6, 6, 4),
    directed = TRUE
  )
  im <- Infomap(args = args, silent = TRUE, ...)
  im$add_igraph(g)
  im$run()
  im$codelength
}

test_that("add_igraph propagates directed graphs to run() by default", {
  skip_if_not_installed("igraph")
  directed <- directed_igraph_codelength(directed = TRUE)
  undirected <- directed_igraph_codelength(directed = FALSE)
  # Precondition: the two flow models are distinguishable here.
  expect_gt(abs(directed - undirected), 0.1)

  expect_equal(directed_igraph_codelength(), directed)
})

test_that("add_igraph does NOT override an opts-supplied flow_model", {
  skip_if_not_installed("igraph")
  # Construction-time flow_model takes precedence; directed propagation
  # from add_igraph() must not kick in.
  expect_equal(
    directed_igraph_codelength(flow_model = "undirected"),
    directed_igraph_codelength(directed = FALSE)
  )
})

test_that("add_igraph does NOT override raw args specifying a flow model", {
  skip_if_not_installed("igraph")
  expect_equal(
    directed_igraph_codelength(args = "--flow-model undirected"),
    directed_igraph_codelength(directed = FALSE)
  )
  # Flags can be written together, and with the value right after them
  for (args in c("-2f undirected", "-2fundirected", "-fundirected")) {
    expect_equal(
      directed_igraph_codelength(args = args),
      directed_igraph_codelength(directed = FALSE)
    )
  }
})
