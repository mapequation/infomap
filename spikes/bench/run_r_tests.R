args <- commandArgs(trailingOnly = TRUE)
library(testthat)
res <- as.data.frame(test_dir(args[[1]], package = "infomap", load_package = "installed", reporter = "silent", stop_on_failure = FALSE))
cat(sprintf("tests=%d expectations=%d failed=%d errors=%d skipped=%d warnings=%d\n",
            nrow(res), sum(res$nb), sum(res$failed), sum(res$error), sum(res$skipped), sum(res$warning)))
bad <- res[res$failed > 0 | res$error, c("file", "test")]
if (nrow(bad)) print(bad, row.names = FALSE, right = FALSE)
