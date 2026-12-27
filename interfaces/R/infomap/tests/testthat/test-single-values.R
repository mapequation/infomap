# A method that takes one value gets exactly that value to the engine, or stops.
#
# The generated SWIG functions take the first element of a longer vector and
# read outside an empty one, which ended the R process. R's conversions read a
# factor as its level codes and drop the fraction of a number.

two_layers <- function() {
  im <- Infomap(silent = TRUE)
  im$add_multilayer_intra_links(list(c(1, 1, 2), c(2, 1, 2)))
  im
}

single_id_calls <- list(
  add_link_source = function(id) Infomap(silent = TRUE)$add_link(id, 2),
  add_link_target = function(id) Infomap(silent = TRUE)$add_link(1, id),
  remove_link_source = function(id) two_layers()$remove_link(id, 2),
  remove_link_target = function(id) two_layers()$remove_link(1, id),
  intra_layer = function(id) two_layers()$add_multilayer_intra_link(id, 1, 2),
  intra_source = function(id) two_layers()$add_multilayer_intra_link(1, id, 2),
  intra_target = function(id) two_layers()$add_multilayer_intra_link(1, 1, id),
  inter_source = function(id) two_layers()$add_multilayer_inter_link(id, 1, 2),
  inter_node = function(id) two_layers()$add_multilayer_inter_link(1, id, 2),
  inter_target = function(id) two_layers()$add_multilayer_inter_link(1, 1, id),
  meta_node = function(id) two_layers()$set_meta_data(id, 1),
  meta_category = function(id) two_layers()$set_meta_data(1, id),
  bipartite_start = function(id) two_layers()$set_bipartite_start_id(id),
  get_name = function(id) two_layers()$get_name(id),
  get_state_name = function(id) two_layers()$get_state_name(id),
  multilayer_node_layer = function(id) multilayer_node(id, 1),
  multilayer_node_node = function(id) multilayer_node(1, id)
)

single_weight_calls <- list(
  add_link = function(w) Infomap(silent = TRUE)$add_link(1, 2, w),
  multilayer = function(w) {
    two_layers()$add_multilayer_link(c(1, 1), c(2, 2), w)
  },
  intra = function(w) two_layers()$add_multilayer_intra_link(1, 1, 2, w),
  inter = function(w) two_layers()$add_multilayer_inter_link(1, 1, 2, w)
)

test_that("a single id is one whole number, or refused", {
  for (name in names(single_id_calls)) {
    call <- single_id_calls[[name]]
    expect_error(call(c(1, 2)), "must be a single value", info = name)
    expect_error(call(1.5), "must be a whole number", info = name)
    expect_error(call(NA), "cannot be missing", info = name)
    expect_error(call(3e9), "larger than", info = name)
    expect_error(call(integer(0)), "must be a single value", info = name)
  }
})

test_that("a single weight is one number, or refused", {
  for (name in names(single_weight_calls)) {
    call <- single_weight_calls[[name]]
    expect_error(call(c(1, 2)), "must be a single number", info = name)
    expect_error(call(numeric(0)), "must be a single number", info = name)
  }
})

test_that("a multilayer node is a layer id and a node id", {
  im <- two_layers()
  expect_error(im$add_multilayer_link(c(1, 1, 9), c(2, 2)), "2 values")
  expect_error(im$add_multilayer_link(c(1, 1), 2), "2 values")
})

test_that("a factor id is its label, not its level code", {
  im <- Infomap(silent = TRUE)
  im$add_nodes(list(c(1, "one"), c(7, "seven")))
  expect_identical(im$get_name(factor("7")), "seven")
  expect_identical(unclass(multilayer_node(factor("7"), 2))[["layer_id"]], 7L)
})

test_that("a level is a whole number, or refused", {
  im <- Infomap(silent = TRUE)
  im$add_links(list(c(1, 2), c(2, 3), c(3, 1)))
  im$run()
  out <- tempfile(fileext = ".clu")
  calls <- list(
    get_modules = function(level) im$get_modules(level = level),
    get_nodes = function(level) im$get_nodes(level = level),
    as_data_frame = function(level) as.data.frame(im, level = level),
    write_clu = function(level) im$write_clu(out, level = level)
  )
  for (name in names(calls)) {
    for (level in list(1.5, "x", NA)) {
      expect_error(
        calls[[name]](level),
        "`?level`? must be a whole number",
        info = name
      )
    }
    expect_error(calls[[name]](c(1, 2)), "single value", info = name)
    expect_no_error(calls[[name]](-1))
  }
})

test_that("a flag is TRUE or FALSE, or refused", {
  im <- Infomap(silent = TRUE)
  im$add_links(list(c(1, 2), c(2, 3), c(3, 1)))
  im$run()
  file <- tempfile(fileext = ".txt")
  out <- tempfile(fileext = ".out")
  writeLines("1 2", file)
  calls <- list(
    accumulate = function(x) {
      Infomap(silent = TRUE)$read_file(file, accumulate = x)
    },
    get_modules = function(x) im$get_modules(states = x),
    get_multilevel_modules = function(x) im$get_multilevel_modules(states = x),
    get_nodes = function(x) im$get_nodes(states = x),
    as_data_frame = function(x) as.data.frame(im, states = x),
    write_clu = function(x) im$write_clu(out, states = x),
    write_tree = function(x) im$write_tree(out, states = x),
    write_flow_tree = function(x) im$write_flow_tree(out, states = x),
    write_newick = function(x) im$write_newick(out, states = x),
    write_json = function(x) im$write_json(out, states = x),
    write_csv = function(x) im$write_csv(out, states = x),
    write_pajek = function(x) im$write_pajek(out, flow = x)
  )
  for (name in names(calls)) {
    call <- calls[[name]]
    expect_error(call("no"), "must be TRUE or FALSE", info = name)
    expect_error(call(NA), "must be TRUE or FALSE", info = name)
    expect_error(call(c(TRUE, FALSE)), "single value", info = name)
    expect_no_error(call(TRUE))
    expect_no_error(call(FALSE))
  }
})

test_that("an unknown or unnamed option is refused with and without opts", {
  opts <- infomap_options(silent = TRUE)
  im <- Infomap(opts = opts)
  im$add_link(1, 2)
  for (given in list(NULL, opts)) {
    expect_error(Infomap(opts = given, num_trails = 5), "num_trails")
    expect_error(im$run(opts = given, num_trails = 5), "num_trails")
    expect_error(Infomap(NULL, given, 5), "must be named")
  }
  expect_no_error(Infomap(opts = opts, num_trials = 5))
})

# as.integer(), as.logical() and as.numeric() read some values as other values.
# The functions in engine_values.R check the value first, so methods use those.
test_that("no method converts a value to the engine by itself", {
  methods <- c(InfomapClass$public_methods, InfomapClass$private_methods)
  # Reads the engine's own result.
  methods$as_communities <- NULL
  for (name in names(methods)) {
    used <- intersect(
      all.names(body(methods[[name]])),
      c("as.integer", "as.logical", "as.numeric", "as.double")
    )
    expect_identical(used, character(0), info = name)
  }
})
