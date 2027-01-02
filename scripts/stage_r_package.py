#!/usr/bin/env python3
"""Stage the infomap R package for `R CMD build` or in-place install.

The hand-edited skeleton at interfaces/R/infomap/ does not contain the C++
core or the SWIG-generated wrapper. This script copies them in and renders
Makevars and Makevars.win with an explicit OBJECTS list.

Two modes:

  --out-dir DIR       Stage a self-contained copy of the package into DIR
                      (used by `make build-r-stage`).

  --in-place          Stage into the skeleton itself. bootstrap.R does this
                      for r-universe, and the configure script for an install
                      from a checkout of the repository.
"""

from __future__ import annotations

import argparse
import shutil
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
SKELETON = REPO_ROOT / "interfaces" / "R" / "infomap"
GENERATED = REPO_ROOT / "interfaces" / "R" / "generated"
SRC = REPO_ROOT / "src"
VENDOR = REPO_ROOT / "vendor"


def copy_tree(src: Path, dest: Path) -> None:
    if dest.exists():
        shutil.rmtree(dest)
    shutil.copytree(src, dest)


def stage(package: Path) -> None:
    if package != SKELETON:
        copy_tree(SKELETON, package)
    package_src = package / "src"

    for pattern in ("*.o", "*.so", "*.dll", "*.dylib"):
        for path in package_src.rglob(pattern):
            path.unlink()

    shutil.copyfile(GENERATED / "infomap_wrap.cpp", package_src / "infomap_wrap.cpp")
    # Rename the SWIG-generated R wrapper at stage time. Its default name
    # `infomap.R` collides with the user-facing facade `Infomap.R` on
    # case-insensitive filesystems (macOS HFS+/APFS, Windows NTFS).
    shutil.copyfile(GENERATED / "infomap.R", package / "R" / "swig_bindings.R")

    # The SWIG-generated wrapper has `#include "src/Infomap.h"`, so the
    # repo's src/ tree must be copied to <pkg>/src/src/ for the include
    # to resolve when -I. is on the include path.
    copy_tree(SRC, package_src / "src")
    for library in ("nlohmann_json", "fmt"):
        copy_tree(VENDOR / library, package / "inst" / library)

    sources = sorted(path for path in SRC.rglob("*.cpp") if path.name != "main.cpp")
    objects = ["infomap_wrap.o"] + [
        f"src/{path.relative_to(SRC).with_suffix('.o').as_posix()}" for path in sources
    ]
    template = package_src / "Makevars.in"
    makevars = template.read_text(encoding="utf-8").replace(
        "@OBJECTS@", " \\\n".join(f"  {path}" for path in objects)
    )
    for name in ("Makevars", "Makevars.win"):
        (package_src / name).write_text(makevars, encoding="utf-8")
    if package != SKELETON:
        template.unlink()


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--out-dir", type=Path)
    mode.add_argument("--in-place", action="store_true")
    args = parser.parse_args()

    package = SKELETON if args.in_place else args.out_dir.resolve()
    stage(package)
    print(f"Staged infomap R package into {package}.", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
