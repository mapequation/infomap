#!/usr/bin/env python3
"""Compile the C++ sources with stricter Clang warnings than the build and fail on any.

The flags are kept out of the build itself, so that a newer compiler with new warnings does
not stop a user. Nothing is linked or optimized: this takes seconds.

    python scripts/check_strict_warnings.py [--cxx clang++] [--jobs 8]
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]

FLAGS = [
    "-Wall",
    "-Wextra",
    "-pedantic",
    # Values that silently lose width, sign or fraction
    "-Wconversion",
    "-Wsign-conversion",
    "-Wold-style-cast",
    "-Wcast-qual",
    "-Wcast-align",
    # Code that does something else than it looks like
    "-Wshadow",
    "-Wcomma",
    "-Wextra-semi",
    "-Wformat=2",
    "-Wimplicit-fallthrough",
    "-Wnon-virtual-dtor",
    "-Woverloaded-virtual",
    "-Wunreachable-code",
    # Comments that describe another signature
    "-Wdocumentation",
]

FEATURES = ["LOSSY_MAP_EQUATION", "REGULARIZED_MULTILAYER"]

# The columnar engine numbers its units and modules with int, where -1 is none, and indexes
# vectors with them. Every other warning applies there too.
INT_INDEXED = "src/columnar/"

WARNING = re.compile(
    r"^(?P<path>[^:\n]+):(?P<line>\d+):\d+: (?P<kind>warning|(?:fatal )?error): (?P<text>.*)$"
)


def compile_file(cxx: str, features: bool, source: Path) -> tuple[int, str]:
    command = [cxx, "-std=c++14", "-fsyntax-only", "-fno-caret-diagnostics", *FLAGS]
    command += [
        "-isystem",
        "vendor/nlohmann_json/include",
        "-isystem",
        "vendor/fmt/include",
    ]
    command += [f"-DINFOMAP_FEATURE_{name}={int(features)}" for name in FEATURES]
    proc = subprocess.run(
        [*command, str(source.relative_to(REPO))],
        cwd=REPO,
        capture_output=True,
        text=True,
        check=False,
    )
    return proc.returncode, proc.stderr


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    args = parser.parse_args()

    jobs = [
        (features, source)
        for features in (False, True)
        for source in sorted((REPO / "src").rglob("*.cpp"))
    ]
    with ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(lambda job: compile_file(args.cxx, *job), jobs))

    found: set[tuple[str, int, str]] = set()
    for (_, source), (returncode, stderr) in zip(jobs, results, strict=True):
        errors = False
        for line in stderr.splitlines():
            match = WARNING.match(line)
            if not match:
                continue
            path = os.path.normpath(match["path"])
            if path.startswith(INT_INDEXED) and "[-Wsign-conversion]" in match["text"]:
                continue
            errors = errors or match["kind"] != "warning"
            found.add((path, int(match["line"]), match["text"]))
        if returncode != 0 and not errors:
            sys.exit(f"check_strict_warnings: {args.cxx} failed on {source}:\n{stderr}")

    for path, line, text in sorted(found):
        print(f"{path}:{line}: {text}")
    if found:
        print(
            "\nStrict warnings found. Fix: make the conversion or the intent explicit in the code."
        )
        return 1
    print(f"No strict warnings in {len(jobs) // 2} files.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
