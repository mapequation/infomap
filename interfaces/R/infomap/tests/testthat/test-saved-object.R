# R reads an external pointer back from a file as null, and following it ends
# the R process. So without the check, these tests crash instead of failing.

save_and_load <- function(x) {
  file <- tempfile(fileext = ".rds")
  on.exit(unlink(file))
  saveRDS(x, file)
  readRDS(file)
}

expect_lost <- function(object, label = NULL) {
  expect_error(object, "was saved and loaded", fixed = TRUE, label = label)
}

links <- cbind(c(1, 1, 2, 3, 4, 4, 5), c(2, 3, 3, 4, 5, 6, 6))

test_that("the fields of a loaded Infomap object give an error", {
  im <- Infomap(silent = TRUE)
  im$add_links(links)
  im$run()
  loaded <- save_and_load(im)

  # These two hand out the pointers themselves
  fields <- setdiff(names(InfomapClass$active), c("swig", "network"))
  for (field in fields) {
    expect_lost(suppressWarnings(loaded[[field]]), label = field)
  }
  expect_equal(im$num_nodes, 6L)
})

test_that("the methods of a loaded Infomap object give an error", {
  loaded <- save_and_load(Infomap(silent = TRUE))

  expect_lost(loaded$add_node(1, "a"))
  expect_lost(loaded$add_state_node(1, 1))
  expect_lost(loaded$set_name(1, "a"))
  expect_lost(loaded$add_link(1, 2))
  expect_lost(loaded$add_links(links))
  expect_lost(loaded$add_multilayer_link(c(1, 1), c(2, 1)))
  expect_lost(loaded$run())
  expect_lost(loaded$run(initial_partition = c(`1` = 1)))
  expect_lost(loaded$write_tree(tempfile()))
  expect_lost(print(loaded))
  expect_lost(as.data.frame(loaded))
})

test_that("a loaded cluster_infomap() result keeps all but its model", {
  result <- cluster_infomap(links, silent = TRUE)
  loaded <- save_and_load(result)

  kept <- setdiff(names(result), "model")
  expect_equal(loaded[kept], result[kept])
  expect_equal(as.data.frame(loaded), as.data.frame(result))
  expect_output(print(loaded), "modules: 2")
  expect_lost(loaded$model$codelength)
})
