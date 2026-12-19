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

test_that("main() reports errors and rejects tokens with whitespace", {
  out <- tempfile("out")
  dir.create(out)
  on.exit(unlink(out, recursive = TRUE))

  expect_error(
    main(c(file.path(out, "missing.net"), out, "--silent")),
    "missing.net"
  )
  expect_error(main(c("my net.net", out)), "whitespace")
  expect_error(main(c(NA, out)), "missing values")
})
