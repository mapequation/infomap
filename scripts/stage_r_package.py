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
C_INTERFACE = REPO_ROOT / "interfaces" / "c"
R_C_INTERFACE = REPO_ROOT / "interfaces" / "R" / "c_interface"
SRC = REPO_ROOT / "src"
VENDOR = REPO_ROOT / "vendor"


def copy_tree(src: Path, dest: Path) -> None:
    if dest.exists():
        shutil.rmtree(dest)
    shutil.copytree(src, dest)


def stage_swig(package: Path) -> list[str]:
    shutil.copyfile(GENERATED / "infomap_wrap.cpp", package / "src/infomap_wrap.cpp")
    # Rename the SWIG-generated R wrapper at stage time. Its default name
    # `infomap.R` collides with the user-facing facade `Infomap.R` on
    # case-insensitive filesystems (macOS HFS+/APFS, Windows NTFS).
    shutil.copyfile(GENERATED / "infomap.R", package / "R" / "swig_bindings.R")
    return ["infomap_wrap.o"]


def stage_c_interface(package: Path) -> list[str]:
    for name in ("infomap.h", "infomap.cpp"):
        shutil.copyfile(C_INTERFACE / name, package / "src" / name)
    shutil.copyfile(R_C_INTERFACE / "infomap_r.c", package / "src" / "infomap_r.c")
    shutil.copyfile(R_C_INTERFACE / "c_bindings.R", package / "R" / "c_bindings.R")
    (package / "R" / "swig_delete_aliases.R").unlink()
    with (package / "NAMESPACE").open("a", encoding="utf-8") as namespace:
        namespace.write(
            'S3method("$",infomap_handle)\nS3method(print,infomap_handle)\n'
        )
    return ["infomap.o", "infomap_r.o"]


def stage(package: Path, binding: str) -> None:
    if package != SKELETON:
        copy_tree(SKELETON, package)
    package_src = package / "src"

    for pattern in ("*.o", "*.so", "*.dll", "*.dylib"):
        for path in package_src.rglob(pattern):
            path.unlink()

    if binding == "c":
        units = stage_c_interface(package)
    else:
        units = stage_swig(package)

    # The SWIG-generated wrapper has `#include "src/Infomap.h"`, so the
    # repo's src/ tree must be copied to <pkg>/src/src/ for the include
    # to resolve when -I. is on the include path.
    copy_tree(SRC, package_src / "src")
    for library in ("nlohmann_json", "fmt"):
        copy_tree(VENDOR / library, package / "inst" / library)

    sources = sorted(path for path in SRC.rglob("*.cpp") if path.name != "main.cpp")
    objects = units + [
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
    parser.add_argument(
        "--binding",
        choices=("swig", "c"),
        default="swig",
        help="c is a trial of interfaces/c, and needs --out-dir",
    )
    args = parser.parse_args()
    if args.in_place and args.binding == "c":
        parser.error("--binding c changes files of the package, so it needs --out-dir")

    package = SKELETON if args.in_place else args.out_dir.resolve()
    stage(package, args.binding)
    print(f"Staged infomap R package into {package}.", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
