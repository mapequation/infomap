# One value, many types: every way in gives the same network, or refuses.
#
# A link is three numbers, R has several types for each of them (integer,
# double, logical, character, factor, complex) and the package has several ways
# in (add_link, add_links with a data frame, a matrix or a list, add_igraph).
# Each way in converts the value by itself. A value the engine can hold must
# arrive unchanged or be refused, and a value it cannot hold must be refused.
# Reading it as some other value and carrying on is the failure.

contract_links <- data.frame(
  source = c(0, 1, 2, 2, 3, 4),
  target = c(1, 2, 0, 3, 4, 2),
  weight = c(1, 2.5, 1, 4, 0.5, 1)
)

# Flow straight from the link weights and no search: the links of the result
# are the network as the engine read it.
contract_infomap <- function() {
  Infomap(silent = TRUE, no_infomap = TRUE, flow_model = "rawdir")
}

network_of <- function(im) {
  im$run()
  links <- im$get_links()
  links <- links[order(links$source, links$target), ]
  paste(links$source, links$target, format(links$weight, digits = 15))
}

contract_entries <- list(
  add_link = function(source, target, weight) {
    im <- contract_infomap()
    for (i in seq_along(source)) {
      im$add_link(source[[i]], target[[i]], weight[[i]])
    }
    im
  },
  data_frame = function(source, target, weight) {
    im <- contract_infomap()
    im$add_links(data.frame(
      source = source,
      target = target,
      weight = weight,
      stringsAsFactors = FALSE
    ))
    im
  },
  list = function(source, target, weight) {
    im <- contract_infomap()
    im$add_links(lapply(seq_along(source), function(i) {
      list(source[[i]], target[[i]], weight[[i]])
    }))
    im
  }
)

expected_network <- network_of(contract_entries$data_frame(
  contract_links$source,
  contract_links$target,
  contract_links$weight
))

# TRUE if the links were read as `expected`, FALSE if the call was refused.
# Fails if they were read as anything else.
same_or_refused <- function(build, expected, what) {
  got <- tryCatch(suppressWarnings(network_of(build())), error = function(e) {
    NULL
  })
  if (is.null(got)) {
    return(FALSE)
  }
  expect_identical(got, expected, info = what)
  TRUE
}

must_refuse <- function(build, what) {
  got <- tryCatch(suppressWarnings(network_of(build())), error = function(e) {
    NULL
  })
  expect_null(got, info = paste(what, "was accepted"))
}

id_types <- list(
  double = as.double,
  integer = as.integer,
  character = as.character,
  factor = function(x) factor(x),
  complex = as.complex
)

weight_types <- list(
  double = as.double,
  character = as.character,
  factor = function(x) factor(x),
  complex = as.complex
)

test_that("the reference network is the one entered", {
  expect_identical(
    expected_network,
    c("0 1 1.0", "1 2 2.5", "2 0 1.0", "2 3 4.0", "3 4 0.5", "4 2 1.0")
  )
})

test_that("an id of any type is that id, or refused", {
  for (entry in names(contract_entries)) {
    for (type in names(id_types)) {
      convert <- id_types[[type]]
      accepted <- same_or_refused(
        function() {
          contract_entries[[entry]](
            convert(contract_links$source),
            convert(contract_links$target),
            contract_links$weight
          )
        },
        expected_network,
        paste(type, "ids through", entry)
      )
      if (type %in% c("double", "integer")) {
        expect_true(accepted, info = paste(type, "ids through", entry))
      }
    }
  }
})

test_that("a weight of any type is that weight, or refused", {
  for (entry in names(contract_entries)) {
    for (type in names(weight_types)) {
      convert <- weight_types[[type]]
      accepted <- same_or_refused(
        function() {
          contract_entries[[entry]](
            contract_links$source,
            contract_links$target,
            convert(contract_links$weight)
          )
        },
        expected_network,
        paste(type, "weights through", entry)
      )
      if (type == "double") {
        expect_true(accepted, info = paste(type, "weights through", entry))
      }
    }
  }
})

test_that("an integer or logical weight is that weight, or refused", {
  ones <- contract_links
  ones$weight <- 1
  expected <- network_of(contract_entries$data_frame(
    ones$source,
    ones$target,
    ones$weight
  ))
  for (entry in names(contract_entries)) {
    for (weight in list(1L, TRUE)) {
      same_or_refused(
        function() {
          contract_entries[[entry]](
            ones$source,
            ones$target,
            rep(weight, nrow(ones))
          )
        },
        expected,
        paste(class(weight), "weights through", entry)
      )
    }
  }
})

test_that("a value that is no id is refused", {
  bad_ids <- list(
    1.5,
    -1,
    -0.5,
    2^31,
    2^32,
    NA_real_,
    NA_integer_,
    NaN,
    Inf,
    1.5 + 0i,
    1 + 2i,
    "1.5",
    "one",
    factor("1.5"),
    NA
  )
  for (entry in names(contract_entries)) {
    for (bad in bad_ids) {
      for (position in c("source", "target")) {
        ids <- as.list(contract_links[[position]])
        ids[[4L]] <- bad
        must_refuse(
          function() {
            if (position == "source") {
              contract_entries[[entry]](
                ids,
                contract_links$target,
                contract_links$weight
              )
            } else {
              contract_entries[[entry]](
                contract_links$source,
                ids,
                contract_links$weight
              )
            }
          },
          paste("The", position, "id", format(bad), "through", entry)
        )
      }
    }
  }
})

test_that("a value that is no weight is refused", {
  bad_weights <- list(
    -1,
    NA_real_,
    NaN,
    Inf,
    -Inf,
    1 + 2i,
    2i,
    "heavy",
    factor("2.5"),
    factor("heavy")
  )
  for (entry in names(contract_entries)) {
    for (bad in bad_weights) {
      weights <- as.list(contract_links$weight)
      weights[[4L]] <- bad
      must_refuse(
        function() {
          contract_entries[[entry]](
            contract_links$source,
            contract_links$target,
            weights
          )
        },
        paste("The weight", format(bad), "through", entry)
      )
    }
  }
})

test_that("a matrix of any storage mode is the same links, or refused", {
  ones <- as.matrix(contract_links[c("source", "target")])
  expected <- network_of({
    im <- contract_infomap()
    im$add_links(ones)
    im
  })
  for (mode in c("double", "integer", "character", "complex", "logical")) {
    typed <- ones
    storage.mode(typed) <- mode
    accepted <- same_or_refused(
      function() {
        im <- contract_infomap()
        im$add_links(typed)
        im
      },
      expected,
      paste("A", mode, "matrix")
    )
    if (mode %in% c("double", "integer")) {
      expect_true(accepted, info = paste("A", mode, "matrix"))
    }
  }
})

test_that("the largest id is an id", {
  largest <- .Machine$integer.max
  for (entry in names(contract_entries)) {
    im <- contract_entries[[entry]](0, largest, 1)
    im$run()
    expect_identical(im$get_links()$target, largest, info = entry)
  }
})

test_that("a node weight that is a factor or complex is refused", {
  for (bad in list(factor("2.5"), 1 + 2i)) {
    im <- contract_infomap()
    expect_error(
      im$add_node(1, teleportation_weight = bad),
      "must be numeric"
    )
  }
})

test_that("a negative, missing or infinite node weight is refused", {
  for (bad in list(-1, -0.05, NA, NaN, Inf)) {
    im <- contract_infomap()
    expect_error(
      im$add_node(1, teleportation_weight = bad),
      "Node weight must be finite and non-negative",
      info = format(bad)
    )
    expect_error(
      im$add_state_node(2, 1, teleportation_weight = bad),
      "Node weight must be finite and non-negative",
      info = format(bad)
    )
    expect_error(
      im$add_nodes(list(c(3, "c", bad))),
      "Node weight must be finite and non-negative",
      info = format(bad)
    )
  }
})

test_that("igraph edge weights of any type are the same weights, or refused", {
  skip_if_not_installed("igraph")
  graph_with <- function(weight) {
    graph <- igraph::make_empty_graph(5, directed = TRUE)
    graph <- igraph::add_edges(
      graph,
      as.vector(rbind(contract_links$source + 1, contract_links$target + 1))
    )
    igraph::E(graph)$weight <- weight
    im <- contract_infomap()
    im$add_igraph(graph)
    im
  }
  expected <- network_of(graph_with(contract_links$weight))
  for (type in names(weight_types)) {
    same_or_refused(
      function() graph_with(weight_types[[type]](contract_links$weight)),
      expected,
      paste(type, "edge weights")
    )
  }
  for (bad in list(-1, NA_real_, NaN, Inf, 2i)) {
    weights <- contract_links$weight
    weights[[4L]] <- bad
    must_refuse(
      function() graph_with(weights),
      paste("The edge weight", format(bad))
    )
  }
})
