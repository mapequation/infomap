# SWIG emits delete S4 methods that refer to namespace-qualified helper names,
# while the generated helper functions use shorter R names. Keep the aliases in
# hand-written R code so R CMD check can resolve the methods statically.
delete_infomap__InfomapWrapper <- function(obj) delete_InfomapWrapper(obj)
# The vectors only convert arguments and results, so no object of their classes
# exists and SWIG wraps no destructor for them.
delete_std__vectorT_double_t <- function(obj) invisible(NULL)
delete_std__vectorT_std__string_t <- function(obj) invisible(NULL)
delete_std__vectorT_unsigned_int_t <- function(obj) invisible(NULL)
