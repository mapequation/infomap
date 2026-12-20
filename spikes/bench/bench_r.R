suppressMessages(library(infomap))
best <- function(expr, n = 3) { e <- substitute(expr); env <- parent.frame(); min(vapply(seq_len(n), function(i) system.time(eval(e, env))[["elapsed"]], numeric(1))) }
set.seed(42)
N <- 100000L; M <- 500000L
s <- sample.int(N, M, replace = TRUE); t <- sample.int(N, M, replace = TRUE); keep <- s != t; s <- s[keep]; t <- t[keep]
res <- list()
res$new_ms <- best({ for (i in 1:200) Infomap(silent = TRUE) }, 3) / 200 * 1e3
im <- Infomap(silent = TRUE, two_level = TRUE, seed = 123, num_trials = 1, no_file_output = TRUE)
res$add_link_loop_us_per_call <- best({ im0 <- Infomap(silent = TRUE); for (i in 1:20000) im0$add_link(s[i], t[i]) }, 3) / 20000 * 1e6
res$add_links_bulk_ms <- best({ im1 <- Infomap(silent = TRUE); im1$add_links(data.frame(source = s, target = t)) }, 3) * 1e3
im$add_links(data.frame(source = s, target = t))
res$run_s <- system.time(im$run())[["elapsed"]]
res$codelength <- im$codelength
res$codelength_us_per_call <- best({ for (i in 1:20000) im$codelength }, 3) / 20000 * 1e6
res$get_modules_ms <- best(im$get_modules(), 3) * 1e3
res$get_nodes_ms <- best(im$get_nodes(), 3) * 1e3
res$get_links_ms <- best(im$get_links(), 3) * 1e3
res$as_data_frame_ms <- best(as.data.frame(im), 3) * 1e3
cat(jsonlite::toJSON(res, auto_unbox = TRUE, digits = 6), "\n")
