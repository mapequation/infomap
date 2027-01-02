#!/usr/bin/env python3

import swig_outputs

if __name__ == "__main__":
    raise SystemExit(
        swig_outputs.main(
            "Python",
            "infomap.py",
            wrapper_out="interfaces/python/src/infomap/_swig.py",
            cpp_out="interfaces/python/generated/infomap_wrap.cpp",
        )
    )
