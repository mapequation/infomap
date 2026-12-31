#!/usr/bin/env python3
"""Move the unreleased result changes into RESULT_CHANGES.csv for a release.

RESULT_CHANGES.csv says when a researcher should rerun an analysis that was made
with an older version. The pull request template has the rule for what gets a
row. Until the release, a row has version ``unreleased`` and is in a file for its
topic in ``result-changes/``, so that two pull requests rarely edit the same
lines (#1515). ``search.csv`` holds the one row for all changes to the search.

Before a release, this script appends the rows of every file in
``result-changes/`` to RESULT_CHANGES.csv with the release version in place of
``unreleased``, the search first and then by file name, and deletes those files.

Usage: release_result_changes.py X.Y.Z
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
RESULT_CHANGES = REPO_ROOT / "RESULT_CHANGES.csv"
UNRELEASED_DIR = REPO_ROOT / "result-changes"
UNRELEASED = "unreleased,"
SEARCH = "search.csv"


def release(version: str, table: Path, unreleased_dir: Path) -> int:
    """Append the rows in ``unreleased_dir`` to ``table`` as ``version``.

    Returns the number of rows moved.
    """
    header = table.read_text(encoding="utf-8").splitlines(keepends=True)[0]
    files = sorted(
        unreleased_dir.glob("*.csv"), key=lambda path: (path.name != SEARCH, path.name)
    )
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
        handle.writelines(lines)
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
