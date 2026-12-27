#!/usr/bin/env python3
"""Check that the parts of src/ depend on each other in one direction only.

Every file belongs to one layer, and may include files of its own layer and of the
layers below it. KNOWN lists the includes that point upward today. A new one fails the
check, and so does an entry that is no longer needed, so the list can only get shorter.

Runs through ``make check`` and in CI.
"""

from __future__ import annotations

import argparse
import re
import sys
from fnmatch import fnmatch
from pathlib import Path, PurePosixPath

REPO_ROOT = Path(__file__).resolve().parents[1]

# From the bottom up. The first pattern that matches a file decides its layer.
LAYERS: list[tuple[str, tuple[str, ...]]] = [
    (
        "run",
        ("main.cpp", "Infomap.h", "core/InfomapRun.cpp"),
    ),
    ("flow", ("utils/FlowCalculator*",)),
    (
        "utilities",
        (
            "utils/*",
            "version.h",
            "io/Features.h",
            "io/InfomapError.h",
            "io/RowBuffer.h",
            "io/SafeFile.h",
        ),
    ),
    (
        "settings",
        (
            "io/Config.*",
            "io/OutputFormats.*",
            "io/ParameterCatalog.*",
            "io/ParsedOption.h",
            "io/ProgramInterface.*",
        ),
    ),
    (
        "output",
        (
            "io/Output*",
            "io/PerLevelCodelength.cpp",
            "io/RunMetadata.*",
            "io/RunReport.*",
            "io/TrialResults.*",
        ),
    ),
    (
        "network",
        (
            "io/*",
            "core/CsrLinks.*",
            "core/IdMap.h",
            "core/ImplicitLinks.*",
            "core/StateNetwork.*",
        ),
    ),
    ("search", ("core/*",)),
]
ORDER = ("utilities", "settings", "network", "flow", "search", "output", "run")

KNOWN: set[tuple[str, str]] = {
    ("core/InfomapBase.cpp", "io/OutputPlan.h"),
    ("core/InfomapBase.cpp", "io/RunMetadata.h"),
    ("core/InfomapBase.h", "io/Output.h"),
    ("core/InfomapBase.h", "io/RunMetadata.h"),
    ("core/StateNetwork.cpp", "utils/FlowCalculator.h"),
    ("utils/formatters.h", "io/Config.h"),
}

INCLUDE = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.MULTILINE)


def layer_of(path: str) -> str | None:
    """The layer of a file, given relative to src/."""
    for name, patterns in LAYERS:
        if any(fnmatch(path, pattern) for pattern in patterns):
            return name
    return None


def normalized(path: PurePosixPath) -> str:
    parts: list[str] = []
    for part in path.parts:
        if part == ".." and parts:
            parts.pop()
        else:
            parts.append(part)
    return "/".join(parts)


def includes(src: Path) -> dict[str, list[str]]:
    """The files of src/ that each file of src/ includes itself."""
    files = {
        path.relative_to(src).as_posix(): path
        for path in sorted(src.rglob("*"))
        if path.suffix in {".h", ".cpp"}
    }
    found: dict[str, list[str]] = {}
    for name, path in files.items():
        targets = []
        for include in INCLUDE.findall(path.read_text(encoding="utf-8")):
            beside = normalized(PurePosixPath(name).parent / include)
            target = beside if beside in files else normalized(PurePosixPath(include))
            if target in files:
                targets.append(target)
        found[name] = targets
    return found


def check(
    graph: dict[str, list[str]], known: set[tuple[str, str]]
) -> tuple[list[str], list[tuple[str, str]]]:
    """Return the problems, and the includes that point upward."""
    problems = [
        f"src/{name}: belongs to no layer\n    Fix: add it to LAYERS in scripts/check_layers.py."
        for name in graph
        if layer_of(name) is None
    ]
    upward = []
    for name, targets in graph.items():
        for target in targets:
            own, other = layer_of(name), layer_of(target)
            if own and other and ORDER.index(other) > ORDER.index(own):
                upward.append((name, target))
                if (name, target) not in known:
                    problems.append(
                        f"src/{name}: {own} may not include src/{target}, which is {other}\n"
                        "    Fix: move what is needed to the lower layer, or pass it in as an argument."
                    )
    problems += [
        f"src/{name}: no longer includes src/{target}\n"
        "    Fix: remove the pair from KNOWN in scripts/check_layers.py."
        for name, target in sorted(known - set(upward))
    ]
    return problems, upward


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--src", type=Path, default=REPO_ROOT / "src")
    args = parser.parse_args()
    problems, upward = check(includes(args.src), KNOWN)
    for problem in problems:
        print(problem, file=sys.stderr)
    if problems:
        return 1
    print(f"Layers: {len(upward)} known includes point upward, none are new.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
