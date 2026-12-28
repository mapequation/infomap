test_that("main() runs on a network file and writes to the output directory", {
  # Forward slashes: the engine names the output after the part of the
  # network path behind the last "/", so a Windows path with backslashes
  # would put the whole path into the output file name.
  net <- normalizePath(tempfile(fileext = ".net"), "/", mustWork = FALSE)
  out <- normalizePath(tempfile("out"), "/", mustWork = FALSE)
  dir.create(out)
  on.exit(unlink(c(net, out), recursive = TRUE))
  writeLines(
    c("1 2", "2 3", "3 1", "3 4", "4 5", "5 6", "6 4"),
    net
  )

  expect_identical(main(c(net, out, "--silent", "--clu")), 0L)
  clu <- file.path(out, sub("\\.net$", ".clu", basename(net)))
  expect_true(file.exists(clu))
  modules <- utils::read.table(clu, comment.char = "#")
  expect_equal(nrow(modules), 6L)
  expect_equal(length(unique(modules[[2L]])), 2L)
})

test_that("main() reports errors", {
  out <- tempfile("out")
  dir.create(out)
  on.exit(unlink(out, recursive = TRUE))

  expect_error(
    main(c(file.path(out, "missing.net"), out, "--silent")),
    "missing.net"
  )
  expect_error(main(c(NA, out)), "missing values")
})

test_that("main() takes paths with blanks", {
  dir <- tempfile("with blank ")
  dir.create(dir)
  on.exit(unlink(dir, recursive = TRUE))
  net <- file.path(dir, "my net.net")
  writeLines(c("1 2", "1 3", "2 3", "3 4", "4 5", "4 6", "5 6"), net)
  out <- file.path(dir, "out dir")
  dir.create(out)

  expect_identical(main(c(net, out, "--silent", "--clu")), 0L)
  expect_identical(list.files(out), "my net.clu")
})
