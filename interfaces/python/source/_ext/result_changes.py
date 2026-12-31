"""Write the rows of RESULT_CHANGES.csv into the result changes page.

A line ``<!-- result-changes -->`` in a page is replaced by one section per
release, newest first. The row that applies to any run comes first in its
section, as text. The other rows are a table with the pull requests as links.
"""

from __future__ import annotations

import csv
import re
from itertools import groupby
from pathlib import Path

TABLE = Path(__file__).resolve().parents[4] / "RESULT_CHANGES.csv"
MARKER = "<!-- result-changes -->"
PULL = "https://github.com/mapequation/infomap/pull/"
ANY_RUN = "Any run"
CODE = re.compile(r"(?<!\w)(--[a-z][a-z-]*|\w+\(\)|\w+=\w+|\w*[a-z]_\w+)")


def _text(value: str) -> str:
    return CODE.sub(r"`\1`", value.replace("*", r"\*").replace("|", r"\|"))


def _version_key(row: dict[str, str]) -> tuple[int, ...]:
    return tuple(int(part) for part in row["version"].split("."))


def render(rows: list[dict[str, str]]) -> str:
    """Markdown with one section per version, newest first."""
    lines = []
    ordered = sorted(rows, key=_version_key, reverse=True)
    for version, group in groupby(ordered, key=lambda row: row["version"]):
        release = list(group)
        lines += [f"## {version}", ""]
        for row in release:
            if row["affects"] == ANY_RUN:
                lines += [f"**{ANY_RUN}.** {_text(row['description'])}", ""]
        specific = [row for row in release if row["affects"] != ANY_RUN]
        if specific:
            lines += ["| Rerun if you used | What was wrong | PR |", "|---|---|---|"]
            for row in specific:
                pulls = " ".join(f"[{pr}]({PULL}{pr})" for pr in row["pr"].split())
                lines.append(
                    f"| {_text(row['affects'])} | {_text(row['description'])} | {pulls} |"
                )
            lines.append("")
    return "\n".join(lines)


def _source_read(app, docname: str, source: list[str]) -> None:
    if MARKER not in source[0]:
        return
    app.env.note_dependency(str(TABLE), docname=docname)
    with TABLE.open(encoding="utf-8", newline="") as handle:
        source[0] = source[0].replace(MARKER, render(list(csv.DictReader(handle))))


def setup(app):
    app.connect("source-read", _source_read)
    return {"parallel_read_safe": True, "parallel_write_safe": True}
