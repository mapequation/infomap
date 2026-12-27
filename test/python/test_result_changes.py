"""Shape checks on the list of intended result changes.

RESULT_CHANGES.csv holds the released rows. A pull request adds its rows, with
version ``unreleased``, in a file of its own in result-changes/, so that two
pull requests never edit the same lines (#1515);
scripts/release_result_changes.py moves them into RESULT_CHANGES.csv at a
release. Harnesses that compare Infomap versions read these files, so a row
that a plain CSV reader cannot use, or a flag the CLI does not have, is caught
here.
"""

from __future__ import annotations

import csv
import re
import sys
from pathlib import Path

import pytest

pytestmark = pytest.mark.fast

REPO_ROOT = Path(__file__).resolve().parents[2]
RESULT_CHANGES = REPO_ROOT / "RESULT_CHANGES.csv"
UNRELEASED_DIR = REPO_ROOT / "result-changes"
CATALOG = REPO_ROOT / "src" / "config" / "ParameterCatalog.cpp"

COLUMNS = ["version", "flags", "changes", "description", "issue", "pr"]
CHANGES = {
    "codelength",
    "partition",
    "module-ids",
    "levels",
    "output",
    "warning",
    "error",
    "runs",
}
VERSION = re.compile(r"^(unreleased|\d+\.\d+\.\d+)$")
NUMBERS = re.compile(r"^\d+( \d+)*$")


def _rows(path: Path) -> list[dict[str, str]]:
    text = path.read_text(encoding="utf-8")
    # One row per line, so that a release moves rows line by line.
    assert text.endswith("\n"), f"{path.name}: no newline at the end"
    reader = csv.DictReader(text.splitlines(keepends=True))
    assert reader.fieldnames == COLUMNS, f"{path.name}: header"
    return list(reader)


def _check(name: str, line: int, row: dict[str, str], long_names: set[str]) -> None:
    where = f"{name} line {line}"
    assert None not in row, f"{where}: too many fields"
    assert VERSION.match(row["version"]), f"{where}: version"
    for flag in row["flags"].split():
        assert flag.startswith("--"), f"{where}: use the long flag, not {flag}"
        assert flag[2:] in long_names, f"{where}: unknown flag {flag}"
    changes = row["changes"].split()
    assert changes, f"{where}: changes is empty"
    assert set(changes) <= CHANGES, f"{where}: changes {changes}"
    assert row["description"].strip(), f"{where}: description is empty"
    assert "\n" not in row["description"], f"{where}: description spans lines"
    assert row["issue"] == "" or NUMBERS.match(row["issue"]), f"{where}: issue"
    assert NUMBERS.match(row["pr"]), f"{where}: pr"


def test_rows_use_the_documented_values() -> None:
    long_names = set(re.findall(r'\.longName\("([a-z0-9-]+)"\)', CATALOG.read_text()))
    assert long_names, "no long option names found in the parameter catalog"
    released = _rows(RESULT_CHANGES)
    assert released
    for line, row in enumerate(released, start=2):
        _check(RESULT_CHANGES.name, line, row, long_names)
        assert row["version"] != "unreleased", (
            f"{RESULT_CHANGES.name} line {line}: an unreleased row goes in a file "
            f"of its own in {UNRELEASED_DIR.name}/"
        )
    for path in sorted(UNRELEASED_DIR.glob("*")):
        assert path.suffix == ".csv", f"{UNRELEASED_DIR.name}/{path.name}: not a .csv"
        rows = _rows(path)
        assert rows, f"{UNRELEASED_DIR.name}/{path.name}: no rows"
        for line, row in enumerate(rows, start=2):
            _check(f"{UNRELEASED_DIR.name}/{path.name}", line, row, long_names)
            assert row["version"] == "unreleased", (
                f"{UNRELEASED_DIR.name}/{path.name} line {line}: version must be unreleased"
            )


def test_release_moves_the_unreleased_rows(tmp_path: Path) -> None:
    sys.path.insert(0, str(REPO_ROOT / "scripts"))
    try:
        import release_result_changes
    finally:
        sys.path.pop(0)
    header = ",".join(COLUMNS) + "\n"
    table = tmp_path / "RESULT_CHANGES.csv"
    table.write_text(header + "1.0.0,,output,Old.,,1\n", encoding="utf-8")
    unreleased = tmp_path / "result-changes"
    unreleased.mkdir()
    (unreleased / "b.csv").write_text(
        header + 'unreleased,,codelength,"Later, quoted.",,30\n', encoding="utf-8"
    )
    (unreleased / "a.csv").write_text(
        header + "unreleased,--two-level,levels,Earlier.,7,20\n", encoding="utf-8"
    )

    assert release_result_changes.release("1.1.0", table, unreleased) == 2

    assert table.read_text(encoding="utf-8") == (
        header
        + "1.0.0,,output,Old.,,1\n"
        + "1.1.0,--two-level,levels,Earlier.,7,20\n"
        + '1.1.0,,codelength,"Later, quoted.",,30\n'
    )
    assert list(unreleased.iterdir()) == []
