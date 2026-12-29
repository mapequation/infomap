# The node methods hand the engine whole columns; the network must be the one
# that adding the rows one at a time in input order means: a later name or
# weight of a node replaces an earlier one, and a row without one leaves it alone.

.node_snapshot <- function(im) {
  im$run(no_infomap = TRUE, use_node_weights_as_flow = TRUE, silent = TRUE)
  nodes <- as.data.frame(
    im$get_nodes(states = TRUE)[c("state_id", "node_id", "flow")]
  )
  nodes <- nodes[order(nodes$state_id), ]
  rownames(nodes) <- NULL
  list(names = im$get_names(), nodes = nodes)
}

# A node without a weight has weight 1.
.expected_nodes <- function(names, state_id, weight, node_id = state_id) {
  list(
    names = names,
    nodes = data.frame(
      state_id = as.integer(state_id),
      node_id = as.integer(node_id),
      flow = weight / sum(weight)
    )
  )
}

mixed_rows <- list(
  list(1, "a", 0.5),
  2,
  list(1, teleportation_weight = 2.5),
  c(3, "", "3"),
  list(1, "d"),
  list(3, "e")
)
mixed_nodes <- .expected_nodes(c("1" = "d", "3" = "e"), 1:3, c(2.5, 1, 3))

node_cases <- list(
  plain = list(
    input = list(1, 2, 3),
    expected = .expected_nodes(
      stats::setNames(character(), character()),
      1:3,
      c(1, 1, 1)
    )
  ),
  named_with_repeats = list(
    input = list(list(1, "a"), list(2, "b"), list(1, "c")),
    expected = .expected_nodes(c("1" = "c", "2" = "b"), 1:2, c(1, 1))
  ),
  mixed = list(input = mixed_rows, expected = mixed_nodes),
  named_mapping = list(
    input = list("1" = "a", "2" = list("b", 2), "3" = 7),
    expected = .expected_nodes(
      c("1" = "a", "2" = "b", "3" = "7"),
      1:3,
      c(1, 2, 1)
    )
  ),
  named_mapping_without_weight = list(
    input = list("1" = list("a"), "2" = list("b", 2)),
    expected = .expected_nodes(c("1" = "a", "2" = "b"), 1:2, c(1, 2))
  )
)

for (case_name in names(node_cases)) {
  test_that(sprintf("add_nodes reads the rows in order: %s", case_name), {
    case <- node_cases[[case_name]]
    im <- Infomap(silent = TRUE)
    im$add_nodes(case$input)
    expect_equal(.node_snapshot(im), case$expected)
  })
}

test_that("add_node reads the rows in order", {
  im <- Infomap(silent = TRUE)
  im$add_node(1, "a", 0.5)
  im$add_node(2)
  im$add_node(1, teleportation_weight = 2.5)
  im$add_node(3, "", 3)
  im$add_node(1, "d")
  im$add_node(3, "e")
  expect_equal(.node_snapshot(im), mixed_nodes)
})

test_that("add_state_nodes reads the rows in order", {
  im <- Infomap(silent = TRUE)
  im$set_names(list("1" = "A", "2" = "B"))
  im$add_state_nodes(list(
    c(10, 1),
    list(11, 1, "x"),
    list(10, 2, "y", 2),
    list(20, 2, teleportation_weight = 0.5),
    list(23, 1, "u", 1.5)
  ))
  im$add_state_nodes(list("21" = 3, "24" = 1))
  im$add_state_node(22, 3, name = "z", teleportation_weight = 0.25)
  # A state node keeps its first physical node and name, and its last weight.
  expect_equal(
    .node_snapshot(im),
    .expected_nodes(
      c("1" = "A", "2" = "B"),
      state_id = c(10, 11, 20, 21, 22, 23, 24),
      weight = c(2, 1, 0.5, 1, 0.25, 1.5, 1),
      node_id = c(1, 1, 2, 3, 3, 1, 1)
    )
  )
  expect_identical(
    im$get_state_names(),
    c("11" = "x", "22" = "z", "23" = "u")
  )
})

test_that("set_names keeps the first name", {
  batch <- Infomap(silent = TRUE)
  batch$set_names(list(c(1, "a"), list(2, NULL), list(1, "b")))
  batch$set_names(list("3" = "c"))
  batch$set_name(4, "d")
  expect_identical(
    batch$get_names(),
    c("1" = "a", "2" = "", "3" = "c", "4" = "d")
  )
})

test_that("set_names reads a named mapping by position", {
  im <- Infomap(silent = TRUE)
  im$set_names(list("2" = "b", "1" = NULL, "2" = "c"))
  im$set_names(c("3" = "d"))
  expect_identical(im$get_names(), c("1" = "", "2" = "b", "3" = "d"))
})

test_that("rows of plain numbers and rows of lists give the same links", {
  rows <- list(c(1L, 2L), c(2, 3, 0.5), c(3, 1, 2), c(1, 4))
  plain <- Infomap(silent = TRUE)
  plain$add_links(rows)
  listed <- Infomap(silent = TRUE)
  listed$add_links(lapply(rows, as.list))
  expect_identical(plain$get_links(), listed$get_links())
  expect_equal(plain$get_links()$weight, c(1, 1, 0.5, 2))
})

test_that("add_igraph names nodes and state nodes in one batch", {
  skip_if_not_installed("igraph")
  g <- igraph::make_ring(4)
  igraph::V(g)$name <- c("a", "b", "c", "d")
  im <- Infomap(silent = TRUE)
  im$add_igraph(g)
  expect_identical(
    im$get_names(),
    c("1" = "a", "2" = "b", "3" = "c", "4" = "d")
  )

  igraph::V(g)$phys_id <- c(1, 1, 2, 2)
  states <- Infomap(silent = TRUE)
  states$add_igraph(g)
  expect_identical(
    states$get_state_names(),
    c("1" = "a", "2" = "b", "3" = "c", "4" = "d")
  )
})

test_that("empty batches add nothing", {
  im <- Infomap(silent = TRUE)
  im$add_nodes(list())
  im$add_state_nodes(list())
  im$set_names(list())
  expect_identical(im$num_nodes, 0L)
})
