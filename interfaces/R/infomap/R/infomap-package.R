#' infomap: R bindings for the Infomap network clustering algorithm
#'
#' Infomap decomposes a network into modules by optimally compressing a
#' description of information flows on the network using the Map
#' Equation.
#'
#' @section Main entry points:
#' \itemize{
#'   \item [cluster_infomap()] - one-call clustering for edge lists and igraph graphs.
#'   \item [cluster_infomap_multilayer()] - the same for multilayer networks.
#'   \item [Infomap()] — the R6 class, for more control.
#'   \item [infomap_options()] — build a reusable options list.
#'   \item [as.data.frame.Infomap()] — tidy node-level data.frame.
#' }
#'
#' @keywords internal
#' @useDynLib infomap
#' @importFrom R6 R6Class
#' @importFrom methods new slot as is callNextMethod cacheMetaData extends setClass
"_PACKAGE"
