#!/usr/bin/env python3

import swig_outputs


def scrub_invocation_comment(text: str) -> str:
    """Remove the non-reproducible SWIG invocation banner.

    SWIG R writes the actual invocation (including absolute tmp paths)
    as a comment near the top of the generated R wrapper. The cpp output
    is unaffected. Strip those lines so tracked outputs are reproducible.
    """
    lines = text.splitlines(keepends=True)
    out = []
    skip_next_swig_line = False
    for line in lines:
        if skip_next_swig_line:
            skip_next_swig_line = False
            if line.lstrip().startswith("##") and "swig" in line:
                continue
        if line.startswith("##") and "command line invocation" in line.lower():
            skip_next_swig_line = True
            continue
        out.append(line)
    return "".join(out)


# R CMD check --as-cran requires `R_useDynamicSymbols(dll, FALSE)` to
# constrain the .Call interface to the registered routines table. SWIG's
# R_init_<pkg> registers routines but doesn't call this, triggering a
# WARNING. Append the call inside R_init_infomap.
def patch_r_init_symbol_visibility(text: str) -> str:
    needle = "R_registerRoutines(dll, NULL, CallEntries, NULL, NULL);"
    # Idempotent: skip if already patched.
    if "R_useDynamicSymbols(dll, FALSE);" in text:
        return text
    # NOTE: do not add R_forceSymbols(dll, TRUE) here — SWIG's generated
    # R bindings invoke C entry points by string name via .Call(...), which
    # forceSymbols breaks.
    return text.replace(needle, f"{needle}\n    R_useDynamicSymbols(dll, FALSE);", 1)


if __name__ == "__main__":
    raise SystemExit(
        swig_outputs.main(
            "R",
            "infomap.R",
            wrapper_out="interfaces/R/generated/infomap.R",
            cpp_out="interfaces/R/generated/infomap_wrap.cpp",
            patch_wrapper=scrub_invocation_comment,
            patch_cpp=patch_r_init_symbol_visibility,
        )
    )
