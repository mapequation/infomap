# The node methods hand the engine whole columns; the network must be the one
# the engine's scalar setters build, called once per node in input order.

.swig_of <- function(im) im$.__enclos_env__$private$.swig

.node_snapshot <- function(im) {
  im$run(no_infomap = TRUE, use_node_weights_as_flow = TRUE, silent = TRUE)
  nodes <- as.data.frame(
    im$get_nodes(states = TRUE)[c("state_id", "node_id", "flow")]
  )
  list(
    num_nodes = im$num_nodes,
    names = im$get_names(),
    state_names = im$get_state_names(),
    nodes = nodes[order(nodes$state_id), ]
  )
}

# rows: list of list(node_id, name or NULL, weight or NULL)
.scalar_add_nodes <- function(im, rows) {
  swig <- .swig_of(im)
  for (row in rows) {
    id <- as.integer(row[[1L]])
    name <- row[[2L]]
    weight <- row[[3L]]
    if (!is.null(name) && !is.null(weight)) {
      swig$addNode(id, name, weight)
    } else if (!is.null(name)) {
      swig$addNode(id, name)
    } else if (!is.null(weight)) {
      swig$addNode(id, weight)
    } else {
      swig$addNode(id)
    }
  }
}

node_cases <- list(
  plain = list(
    input = list(1, 2, 3),
    rows = list(list(1, NULL, NULL), list(2, NULL, NULL), list(3, NULL, NULL))
  ),
  named_with_repeats = list(
    input = list(list(1, "a"), list(2, "b"), list(1, "c")),
    rows = list(list(1, "a", NULL), list(2, "b", NULL), list(1, "c", NULL))
  ),
  # Mixed rows: a later row without a name or weight must not clear one.
  mixed = list(
    input = list(
      list(1, "a", 0.5),
      2,
      list(1, teleportation_weight = 2.5),
      c(3, "", "3"),
      list(1, "d"),
      list(3, "e")
    ),
    rows = list(
      list(1, "a", 0.5),
      list(2, NULL, NULL),
      list(1, NULL, 2.5),
      list(3, "", 3),
      list(1, "d", NULL),
      list(3, "e", NULL)
    )
  ),
  named_mapping = list(
    input = list("1" = "a", "2" = list("b", 2), "3" = 7),
    rows = list(list(1, "a", NULL), list(2, "b", 2), list(3, "7", NULL))
  )
)

for (case_name in names(node_cases)) {
  test_that(sprintf("add_nodes builds the scalar network: %s", case_name), {
    case <- node_cases[[case_name]]
    batch <- Infomap(silent = TRUE)
    batch$add_nodes(case$input)
    scalar <- Infomap(silent = TRUE)
    .scalar_add_nodes(scalar, case$rows)
    expect_equal(.node_snapshot(batch), .node_snapshot(scalar))
  })
}

test_that("add_node builds the scalar network", {
  rows <- node_cases$mixed$rows
  single <- Infomap(silent = TRUE)
  for (row in rows) {
    single$add_node(row[[1L]], row[[2L]], row[[3L]])
  }
  scalar <- Infomap(silent = TRUE)
  .scalar_add_nodes(scalar, rows)
  expect_equal(.node_snapshot(single), .node_snapshot(scalar))
})

test_that("add_state_nodes builds the scalar network", {
  batch <- Infomap(silent = TRUE)
  batch$set_names(list("1" = "A", "2" = "B"))
  # Mixed rows: a later row without a name or weight must not clear one.
  batch$add_state_nodes(list(
    c(10, 1),
    list(11, 1, "x"),
    list(10, 2, "y", 2),
    list(20, 2, teleportation_weight = 0.5),
    list(23, 1, "u", 1.5)
  ))
  batch$add_state_nodes(list("21" = 3, "24" = 1))
  batch$add_state_node(22, 3, name = "z", teleportation_weight = 0.25)
  scalar <- Infomap(silent = TRUE)
  swig <- .swig_of(scalar)
  swig$addName(1L, "A")
  swig$addName(2L, "B")
  swig$addStateNode(10L, 1L)
  swig$addStateNode(11L, 1L, "x")
  swig$addStateNode(10L, 2L, "y", 2)
  swig$addStateNode(20L, 2L, 0.5)
  swig$addStateNode(23L, 1L, "u", 1.5)
  swig$addStateNode(21L, 3L)
  swig$addStateNode(24L, 1L)
  swig$addStateNode(22L, 3L, "z", 0.25)
  expect_equal(.node_snapshot(batch), .node_snapshot(scalar))
  expect_identical(batch$get_state_name(11L), "x")
  expect_true(.swig_of(batch)$network()$haveStateNodeWeights())
})

test_that("set_names keeps the first name, like the scalar setter", {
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
