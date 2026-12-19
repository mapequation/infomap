#!/usr/bin/env python3
"""Move the unreleased result changes into RESULT_CHANGES.csv for a release.

A pull request that changes results on purpose adds its rows, with version
``unreleased``, to a file of its own in ``result-changes/``. Two pull requests
then never edit the same lines, so they cannot conflict, as they did when each
appended a row at the end of RESULT_CHANGES.csv (#1515).

Before a release, this script appends the rows of every file in
``result-changes/`` to RESULT_CHANGES.csv with the release version in place of
``unreleased``, ordered by pull request, and deletes those files.

Usage: release_result_changes.py X.Y.Z
"""

from __future__ import annotations

import argparse
import csv
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
RESULT_CHANGES = REPO_ROOT / "RESULT_CHANGES.csv"
UNRELEASED_DIR = REPO_ROOT / "result-changes"
UNRELEASED = "unreleased,"


def _pr_order(line: str) -> tuple[int, str]:
    pr = next(csv.reader([line]))[5].split()
    return (int(pr[0]) if pr else 0, line)


def release(version: str, table: Path, unreleased_dir: Path) -> int:
    """Append the rows in ``unreleased_dir`` to ``table`` as ``version``.

    Returns the number of rows moved.
    """
    header = table.read_text(encoding="utf-8").splitlines(keepends=True)[0]
    files = sorted(unreleased_dir.glob("*.csv"))
    lines = []
    for path in files:
        content = path.read_text(encoding="utf-8").splitlines(keepends=True)
        if not content or content[0] != header:
            raise SystemExit(
                f"{path}: the first line must be the header of {table.name}"
            )
        for line in content[1:]:
            if not line.startswith(UNRELEASED):
                raise SystemExit(f"{path}: a row whose version is not unreleased")
            lines.append(version + "," + line[len(UNRELEASED) :].rstrip("\n") + "\n")
    with table.open("a", encoding="utf-8", newline="") as handle:
        handle.writelines(sorted(lines, key=_pr_order))
    for path in files:
        path.unlink()
    return len(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("version", help="the release version, X.Y.Z")
    args = parser.parse_args(argv)
    if not re.fullmatch(r"\d+\.\d+\.\d+", args.version):
        parser.error("the version must be X.Y.Z")
    moved = release(args.version, RESULT_CHANGES, UNRELEASED_DIR)
    print(f"{moved} rows moved to {RESULT_CHANGES.name} as {args.version}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
