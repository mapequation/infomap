suppressMessages(library(infomap))
best <- function(expr, n = 5) { e <- substitute(expr); env <- parent.frame(); min(vapply(seq_len(n), function(i) system.time(eval(e, env))[["elapsed"]], numeric(1))) }
im <- Infomap(silent = TRUE); sw <- im$swig
K <- 50000L
a <- best({ for (i in 1:K) sw$addLinks(1L, 2L, 1.0) }) / K * 1e6
b <- best({ for (i in 1:K) im$add_link(1L, 2L) }) / K * 1e6
c <- best({ for (i in 1:K) sw$codelength() }) / K * 1e6
cat(sprintf("backend addLinks(1 link): %.2f us; facade add_link: %.2f us; backend codelength(): %.2f us\n", a, b, c))
if (exists("im_add_links", envir = asNamespace("infomap"))) {
  f <- get("im_add_links", envir = asNamespace("infomap")); p <- get("im_new", envir = asNamespace("infomap"))("--silent")
  d <- best({ for (i in 1:K) f(p, 1L, 2L, 1.0) }) / K * 1e6
  cat(sprintf("direct im_add_links: %.2f us\n", d))
}
