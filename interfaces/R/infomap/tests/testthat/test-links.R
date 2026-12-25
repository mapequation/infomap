test_that("get_links returns input weights before run", {
  im <- Infomap(silent = TRUE, directed = TRUE)
  im$add_links(data.frame(
    source = c(2, 1, 3),
    target = c(3, 2, 1),
    weight = c(1.5, 2.5, 3.5)
  ))

  links <- im$get_links()
  expect_s3_class(links, "data.frame")
  expect_named(links, c("source", "target", "weight", "flow"))
  expect_equal(nrow(links), 3L)

  links <- links[order(links$source, links$target), ]
  row.names(links) <- NULL
  expect_equal(links$source, c(1L, 2L, 3L))
  expect_equal(links$target, c(2L, 3L, 1L))
  expect_equal(links$weight, c(2.5, 1.5, 3.5))
  expect_equal(links$flow, c(0, 0, 0))
})

test_that("get_links returns link flow after run", {
  im <- Infomap(silent = TRUE, directed = TRUE, num_trials = 1L)
  im$add_links(list(c(1, 2, 2.5), c(2, 3, 1.5), c(3, 1, 3.5)))
  im$run()

  links <- im$get_links()
  expect_s3_class(links, "data.frame")
  expect_named(links, c("source", "target", "weight", "flow"))
  expect_equal(nrow(links), 3L)
  expect_type(links$flow, "double")
  expect_false(anyNA(links$flow))
  expect_true(any(links$flow > 0))

  expect_equal(im$links, links)
  expect_equal(im$flow_links, links[c("source", "target", "flow")])
})

test_that("get_links returns an empty data frame for empty networks", {
  im <- Infomap(silent = TRUE)
  links <- im$get_links()

  expect_s3_class(links, "data.frame")
  expect_named(links, c("source", "target", "weight", "flow"))
  expect_equal(nrow(links), 0L)
  expect_type(links$source, "integer")
  expect_type(links$target, "integer")
  expect_type(links$weight, "double")
  expect_type(links$flow, "double")
})

test_that("remove_links reads a data frame or matrix row by row", {
  remaining <- function(im) {
    links <- im$get_links()
    paste(links$source, links$target)
  }

  links <- data.frame(source = c(1, 2, 3), target = c(2, 3, 4))
  im <- Infomap(silent = TRUE)
  im$add_links(links)
  im$remove_links(links)
  expect_equal(im$num_links, 0L)

  network <- data.frame(source = c(1, 3, 1, 2), target = c(2, 4, 3, 4))
  im <- Infomap(silent = TRUE)
  im$add_links(network)
  im$remove_links(data.frame(source = c(1, 3), target = c(2, 4)))
  expect_setequal(remaining(im), c("1 3", "2 4"))

  im <- Infomap(silent = TRUE)
  im$add_links(network)
  im$remove_links(cbind(c(1, 3), c(2, 4), c(1, 1)))
  expect_setequal(remaining(im), c("1 3", "2 4"))

  im <- Infomap(silent = TRUE)
  im$add_links(network)
  im$remove_links(list(c(1, 2), c(3, 4)))
  expect_setequal(remaining(im), c("1 3", "2 4"))
})

test_that("remove_links rejects a table without numeric id columns", {
  im <- Infomap(silent = TRUE)
  im$add_links(data.frame(source = c(1, 2), target = c(2, 3)))
  expect_error(
    im$remove_links(data.frame(source = c("a", "b"), target = c(2, 3))),
    "numeric"
  )
  expect_error(im$remove_links(matrix(1:2, ncol = 1L)), "at least 2 columns")
})

test_that("add_link keeps fractional weights", {
  im <- Infomap(silent = TRUE)
  im$add_link(1, 2, 2.5)
  im$add_link(2, 3, 0.5)
  im$add_link(3, 1)
  links <- im$get_links()
  links <- links[order(links$source, links$target), ]
  expect_equal(links$weight, c(2.5, 0.5, 1))

  bulk <- Infomap(silent = TRUE)
  bulk$add_links(list(c(1, 2, 2.5), c(2, 3, 0.5), c(3, 1, 1)))
  bulk_links <- bulk$get_links()
  bulk_links <- bulk_links[order(bulk_links$source, bulk_links$target), ]
  expect_equal(links$weight, bulk_links$weight)
})

test_that("add_link rejects weights the engine rejects", {
  im <- Infomap(silent = TRUE)
  expect_error(im$add_link(1, 2, -1), "finite and non-negative")
  expect_error(im$add_link(1, 2, Inf), "finite and non-negative")
  expect_error(im$add_link(1, 2, NA_real_), "finite and non-negative")
  expect_error(im$add_link(1, 2, c(1, 2)), "single number")
})
