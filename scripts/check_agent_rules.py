#!/usr/bin/env python3
"""Check the repository rules that a tool can check, so nobody has to remember them.

A rule written as prose in AGENTS.md is easy to miss in a long session; a failing
check with a fix in its message is not. Every finding prints
the file and line, what is wrong, and a ``Fix:`` line that says what to do.

Only lines this branch adds are checked (``git diff`` against the merge base with
BASE, plus untracked files), so old code never has to be cleaned up first. Moved
files are detected as renames and their old lines are not counted as new. When BASE
is another branch, lines and commits that a merge of master brings in are not counted
either: they were checked in the pull requests that put them on master.

Usage:
  check_agent_rules.py [BASE]            rules for this branch's changes and commits
  check_agent_rules.py --message-file F  rules for a commit message (commit-msg hook)

BASE defaults to origin/master. Runs in CI (ci.yml `changes`) and
locally through ``make check``; git hooks are optional and not needed for it.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from collections.abc import Iterable, Iterator
from dataclasses import dataclass
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
MASTER = "origin/master"


@dataclass(frozen=True)
class Finding:
    where: str
    rule: str
    message: str
    fix: str

    def render(self) -> str:
        return f"{self.where}: [{self.rule}] {self.message}\n    Fix: {self.fix}"


# --------------------------------------------------------------------------
# Git helpers
# --------------------------------------------------------------------------


def git(*args: str) -> str:
    return subprocess.run(
        ["git", *args], check=True, capture_output=True, text=True, cwd=REPO_ROOT
    ).stdout


def merge_base(base: str) -> str:
    try:
        return git("merge-base", base, "HEAD").strip()
    except subprocess.CalledProcessError:
        sys.exit(
            f"check_agent_rules: cannot find the merge base with {base!r}.\n"
            f"    Fix: run `git fetch origin master`, or pass another base, "
            f"e.g. `make check CHECK_BASE=master`."
        )


def merge_bases(base: str) -> list[str]:
    """The commits this branch started from: on ``base``, and on master if that is another branch."""
    bases = [merge_base(base)]
    if base != MASTER and git("branch", "--remotes", "--list", MASTER):
        bases.append(merge_base(MASTER))
    return bases


def lines_added_since(base: str) -> dict[str, list[tuple[int, str]]]:
    diff = git(
        "diff",
        "-M",
        "-U0",
        "--no-color",
        "--no-ext-diff",
        # The algorithm decides which lines around moved code count as added, so a
        # setting in the user's git config must not decide it.
        "--diff-algorithm=histogram",
        "--src-prefix=a/",
        "--dst-prefix=b/",
        base,
    )
    out: dict[str, list[tuple[int, str]]] = {}
    path: str | None = None
    line_no = 0
    for raw in diff.splitlines():
        if raw.startswith("+++ "):
            target = raw[4:]
            path = None if target == "/dev/null" else target.removeprefix("b/")
        elif raw.startswith("@@"):
            match = re.match(r"@@ -\S+ \+(\d+)", raw)
            line_no = int(match.group(1)) if match else 0
        elif raw.startswith("+") and path is not None:
            out.setdefault(path, []).append((line_no, raw[1:]))
            line_no += 1
    return out


def added_lines(bases: list[str]) -> dict[str, list[tuple[int, str]]]:
    """Lines in none of ``bases`` per path, working tree and untracked files included."""
    out, *others = (lines_added_since(base) for base in bases)
    for other in others:
        out = {
            path: sorted(set(lines) & set(other[path]))
            for path, lines in out.items()
            if path in other
        }
    for path in git("ls-files", "--others", "--exclude-standard").splitlines():
        try:
            text = (REPO_ROOT / path).read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        out[path] = list(enumerate(text.splitlines(), start=1))
    return out


def changed_paths(bases: list[str]) -> set[str]:
    paths = set.intersection(
        *(
            set(git("diff", "--name-only", "--no-renames", base).splitlines())
            for base in bases
        )
    )
    paths.update(git("ls-files", "--others", "--exclude-standard").splitlines())
    return paths


def commit_messages(bases: list[str]) -> list[tuple[str, str]]:
    log = git("log", "--format=%H%x00%B%x1e", "HEAD", "--not", *bases)
    out = []
    for entry in log.split("\x1e"):
        entry = entry.strip("\n")
        if entry:
            sha, _, body = entry.partition("\x00")
            out.append((sha, body))
    return out


# --------------------------------------------------------------------------
# Which files the line rules look at
# --------------------------------------------------------------------------

GENERATED_OR_VENDORED = (
    "vendor/",
    "test/cpp/vendor/",
    "interfaces/python/generated/",
    "interfaces/R/generated/",
    "interfaces/R/infomap/man/",
    "interfaces/python/src/infomap/_swig.py",
    "interfaces/python/src/infomap/_options.py",
    "interfaces/R/infomap/R/options.R",
    "interfaces/js/src/arguments.ts",
    "test/fixtures/",
    "examples/networks/",
    # The rules' own patterns and test cases quote what the rules look for.
    "scripts/check_agent_rules.py",
    "test/python/test_agent_rules.py",
)

C_LIKE = (".cpp", ".h", ".hpp", ".cc", ".i", ".ts", ".js", ".mjs")
HASH_LIKE = (".py", ".R", ".r", ".sh", ".mk", ".yml", ".yaml", ".toml")
# Workflow and build files refer to the pull request under test, so the
# history rule looks at program code only.
CODE = (*C_LIKE, ".py", ".R", ".r", ".sh")


def is_generated(path: str) -> bool:
    return path.startswith(GENERATED_OR_VENDORED)


def comment_text(path: str, line: str) -> str | None:
    """The comment part of a source line, or None when it has none."""
    stripped = line.strip()
    if path.endswith(C_LIKE):
        if stripped.startswith(("//", "/*", "*")):
            return stripped
        index = line.find(" //")
        return line[index:] if index >= 0 else None
    if path.endswith(HASH_LIKE) or Path(path).name == "Makefile":
        if stripped.startswith("#"):
            return stripped
        index = line.find(" #")
        return line[index:] if index >= 0 else None
    return None


# --------------------------------------------------------------------------
# Line rules
# --------------------------------------------------------------------------

# Comments that tell the story of the change instead of how the code works.
# They are true the day they are written and misleading soon after; the commit
# message and the pull request are where that history belongs.
HISTORY_PHRASES = re.compile(
    r"""(?ix)
    (?<!\bis\ )(?<!\bare\ )(?<!\bbe\ )(?<!\bbeen\ )(?<!\bbeing\ )
    (?<!\bwas\ )(?<!\bwere\ )(?<!\bget\ )(?<!\bgets\ )
    \bused\ to\b
    | \bpreviously\b
    | \bwe\ now\b
    | \bthis\ (?:PR|pull\ request|commit)\b
    | \b(?:was|were|has\ been|have\ been)\ (?:changed|renamed|moved|replaced)\b
    """
)
ISSUE_REFERENCE = re.compile(
    r"(?<![\w&/])#\d{2,5}\b|\b(?:issue|PR|pull request)\s+#?\d{2,5}\b", re.IGNORECASE
)

CXX17 = (
    (
        re.compile(
            r"#\s*include\s*<(optional|string_view|variant|any|filesystem|charconv)>"
        ),
        "header <{0}>",
    ),
    (
        re.compile(
            r"\bstd::(optional|nullopt|string_view|variant|visit|any|filesystem|clamp|apply|invoke_result)\b"
        ),
        "std::{0}",
    ),
    (re.compile(r"\bif\s+constexpr\b"), "if constexpr"),
    (re.compile(r"\bauto\s*&{0,2}\s*\[\s*\w+\s*,"), "a structured binding"),
    (
        re.compile(r"\[\[\s*(nodiscard|maybe_unused|fallthrough)\s*\]\]"),
        "the [[{0}]] attribute",
    ),
    (
        re.compile(
            r"\binline\s+(?:static\s+)?constexpr\b|\bstatic\s+inline\s+constexpr\b"
        ),
        "an inline variable",
    ),
    (re.compile(r"\bnamespace\s+\w+::\w+"), "a nested namespace definition"),
)

SUPPRESSIONS = (
    (
        re.compile(r"\bNOLINT(?:NEXTLINE|BEGIN)?\b(?!\s*\()"),
        "NOLINT without a check name",
        (
            "name the check and the reason: `// NOLINT(bugprone-xyz): why it is safe here`. "
            "Better: change the code so clang-tidy is satisfied."
        ),
    ),
    (
        re.compile(r"#\s*noqa(?!\s*:)"),
        "bare `# noqa`",
        "name the rule and the reason: `# noqa: B905 -- why`. Better: fix the finding.",
    ),
    (
        re.compile(r"#\s*(?:type|pyright):\s*ignore(?!\[)"),
        "bare type-checker ignore",
        (
            "name the error code: `# type: ignore[attr-defined]` or "
            "`# pyright: ignore[reportAttributeAccessIssue]`, and say why. Better: fix the type."
        ),
    ),
)

R6_LATE_METHOD = re.compile(r"\$set\(\s*[\"'](?:public|private|active)[\"']")


def line_findings(added: dict[str, list[tuple[int, str]]]) -> Iterator[Finding]:
    for path, lines in sorted(added.items()):
        if is_generated(path):
            continue
        is_src = path.startswith("src/")
        is_cxx = path.endswith((".cpp", ".h", ".hpp", ".cc"))
        is_code = path.endswith(CODE)
        for line_no, line in lines:
            where = f"{path}:{line_no}"
            comment = comment_text(path, line)
            if comment is not None and is_code and not path.startswith("test/"):
                match = HISTORY_PHRASES.search(comment)
                if match:
                    yield Finding(
                        where,
                        "history-comment",
                        f"the comment tells what changed ({match.group(0)!r}), not how the code works.",
                        "describe the code as it is now, or delete the comment. "
                        "What it used to do belongs in the commit message.",
                    )
                if is_src:
                    match = ISSUE_REFERENCE.search(comment)
                    if match:
                        yield Finding(
                            where,
                            "issue-number-comment",
                            f"the comment points to an issue or PR ({match.group(0).strip()!r}).",
                            "state the reason itself in the comment; the link belongs in the commit "
                            "message. Tests under test/ may cite issues.",
                        )
            if is_cxx and (is_src or path.startswith("test/cpp/")):
                code = line.split("//", 1)[0]
                for pattern, label in CXX17:
                    match = pattern.search(code)
                    if match:
                        what = (
                            label.format(*match.groups()) if match.groups() else label
                        )
                        yield Finding(
                            where,
                            "cxx14",
                            f"{what} is C++17; Infomap builds as C++14 because igraph vendors it as C++14.",
                            "use a C++14 form: a pointer or a bool+value pair for optional, "
                            "const std::string& for string_view, .first/.second or std::tie for "
                            "structured bindings, a plain if for if constexpr, and an out-of-class "
                            "definition for static constexpr members that are odr-used.",
                        )
            for pattern, label, fix in SUPPRESSIONS:
                if comment is not None and pattern.search(comment):
                    yield Finding(where, "bare-suppression", f"{label}.", fix)
            is_r = path.startswith("interfaces/R/") and path.endswith((".R", ".r"))
            if is_r and R6_LATE_METHOD.search(line):
                yield Finding(
                    where,
                    "r6-inline-methods",
                    "an R6 method added with $set(); roxygen2 only documents methods "
                    "defined inside R6::R6Class().",
                    "define the method inline in the R6::R6Class() body.",
                )
            if path == "RESULT_CHANGES.csv" and ",unreleased," in line:
                yield Finding(
                    where,
                    "result-changes-file",
                    "an unreleased row in RESULT_CHANGES.csv; parallel PRs conflict there.",
                    "move the row to result-changes/<pr-number>.csv with the header of "
                    "RESULT_CHANGES.csv. scripts/release_result_changes.py folds it in at release.",
                )


# --------------------------------------------------------------------------
# File rules: generated outputs and release-owned files
# --------------------------------------------------------------------------


@dataclass(frozen=True)
class Generated:
    outputs: tuple[str, ...]
    sources: tuple[str, ...]
    regenerate: str


GENERATED = (
    Generated(
        outputs=(
            "interfaces/python/src/infomap/_options.py",
            "interfaces/R/infomap/R/options.R",
            "interfaces/js/src/arguments.ts",
            "interfaces/parameters/policy.md",
        ),
        sources=("src/", "interfaces/parameters/overrides.json", "scripts/"),
        regenerate="edit src/config/ParameterCatalog.cpp or interfaces/parameters/overrides.json, "
        "then run `make build-binding-options` and `make test-binding-options-freshness`.",
    ),
    Generated(
        outputs=(
            "interfaces/python/generated/",
            "interfaces/python/src/infomap/_swig.py",
        ),
        sources=(
            "src/",
            "interfaces/swig/",
            "scripts/generate_python_swig.py",
            "scripts/swig_outputs.py",
        ),
        regenerate="edit the SWIG interface in interfaces/swig/ or the C++ header, then refresh "
        "with SWIG 4.5.1 and run `make test-python-swig-freshness`.",
    ),
    Generated(
        outputs=("interfaces/R/generated/",),
        sources=(
            "src/",
            "interfaces/swig/",
            "scripts/generate_r_swig.py",
            "scripts/swig_outputs.py",
        ),
        regenerate="edit the SWIG interface in interfaces/swig/ or the C++ header, then run "
        "`make build-r-swig` and `make test-r-swig-freshness`.",
    ),
    Generated(
        outputs=("interfaces/R/infomap/man/", "interfaces/R/infomap/NAMESPACE"),
        sources=("interfaces/R/infomap/R/", "interfaces/R/infomap/DESCRIPTION"),
        regenerate="edit the roxygen comments in interfaces/R/infomap/R/, then run "
        "`make build-r-man` (roxygen2 7.3.3).",
    ),
)


def file_findings(paths: set[str]) -> Iterator[Finding]:
    def touched(prefixes: Iterable[str]) -> list[str]:
        prefixes = tuple(prefixes)
        return sorted(p for p in paths if p.startswith(prefixes))

    for group in GENERATED:
        outputs = touched(group.outputs)
        if outputs and not touched(group.sources):
            for path in outputs:
                yield Finding(
                    path,
                    "generated-file",
                    "a generated file changed, but none of the sources it is generated from did.",
                    f"do not hand-edit it; {group.regenerate}",
                )
    if "CHANGELOG.md" in paths and ".release-please-manifest.json" not in paths:
        yield Finding(
            "CHANGELOG.md",
            "changelog",
            "CHANGELOG.md is written by release-please.",
            "revert the edit; a `feat`, `fix` or `perf` commit subject is what puts a line there.",
        )


# --------------------------------------------------------------------------
# Commit messages
# --------------------------------------------------------------------------

AGENT_SIGNATURE = re.compile(
    r"""(?imx)
    ^co-authored-by:.*\b(?:claude|anthropic|codex|openai|copilot|cursor|devin|gemini|aider)\b
    | ^claude-session:
    | generated\ (?:with|by)\ \[?(?:claude|codex|copilot|cursor|devin|gemini|aider)
    | claude\.ai/code/session
    | ^🤖
    """
)


# Commits with agent attribution on the columnar branch, from before this check. Others have
# built on them, so they are not rewritten. The branch is squashed when it lands on master.
# Do not add to the list: amend a new commit instead.
EXEMPT_COMMITS = frozenset(
    (
        "00c9c1b7b6667dea10e0f3c442b1c4652b47e44f",
        "04da1eab181d01d9efd54ce9c9a257cf017872f4",
        "090d9ab963b24e0e7d0cc2a17e7500f9f493371b",
        "0de361f81d0991f40c4b3b50595a2284f58bd5af",
        "190b452f790b2dd52450f0293130ec0cc542b336",
        "1fa9745258206a8c9f659adbcf30da0d572265eb",
        "2b17dddbd9126a3d3097ffdac11badb10809da55",
        "2d02487b946c0e34a31e1db2f48780fa3d8fa5ed",
        "3a72cbad9e8a6355e6d034fe18f0d810207f848d",
        "3f8820ed062427bb2a9c4c74a808724d85eac5ac",
        "419cf80550b1c28eb0b9211e1b4a68055cd26ca4",
        "4405327b633e5d8987fa51d388137fb2c5118c87",
        "54e41701c418a7d483f68a82861a4604435300bb",
        "583bc3307595d137baafb0f00ec64accc5ce0c66",
        "5945b455b7edf1e4783e8a59e4eab1ee973fca8a",
        "8b362920af7ce10a5bb4c749c39ad4e90bee1c4b",
        "a996ac02d45079b2a391fade69113c80cecefff1",
        "b28de77f52b67d20c341ee8fa252fbe30073fc77",
        "b635649835553fc497219bd112a72c64c0b499f4",
        "fd8912ad73bcd2d5ba3978185ee5851dfda615dc",
    )
)


def text_findings(where: str, text: str) -> Iterator[Finding]:
    for match in AGENT_SIGNATURE.finditer(text):
        yield Finding(
            where,
            "agent-signature",
            f"agent attribution in the text ({match.group(0).strip()!r}).",
            "remove it: commits are written in the author's name, with no co-author "
            "trailers, 'Generated with' footers or session links "
            "(`git commit --amend` rewrites the last commit message).",
        )


# --------------------------------------------------------------------------
# Version pins that AGENTS.md and BUILD.md quote from CI
# --------------------------------------------------------------------------


@dataclass(frozen=True)
class Pin:
    tool: str
    ci_file: str
    ci_pattern: str
    doc_pattern: str


VERSION = r"(\d+\.\d+\.\d+)"
PINS = (
    Pin(
        "Air",
        ".github/workflows/ci.yml",
        r"setup-air@.*\n\s*with:\n\s*version:\s*\"" + VERSION,
        r"\bAir\s+\**" + VERSION,
    ),
    Pin(
        "actionlint",
        ".github/workflows/ci.yml",
        r"ACTIONLINT_VERSION:\s*\"" + VERSION,
        r"\bactionlint\s+\**" + VERSION,
    ),
    Pin(
        "roxygen2",
        "mk/r.mk",
        r"R_ROXYGEN_VERSION\s*:=\s*" + VERSION,
        r"\broxygen2?(?:@|\s+)\**" + VERSION,
    ),
    Pin(
        "SWIG",
        ".github/actions/setup-swig/action.yml",
        r"default:\s*\"" + VERSION,
        r"\bSWIG\s+" + VERSION,
    ),
    Pin(
        "Emscripten",
        ".github/actions/setup-js-build/action.yml",
        r"version:\s*" + VERSION,
        r"\b(?:Emscripten|emsdk (?:install|activate))\s+" + VERSION,
    ),
)
PIN_DOCS = ("AGENTS.md", "BUILD.md")


def pin_findings() -> Iterator[Finding]:
    for pin in PINS:
        ci_text = (REPO_ROOT / pin.ci_file).read_text(encoding="utf-8")
        match = re.search(pin.ci_pattern, ci_text)
        if not match:
            yield Finding(
                pin.ci_file,
                "pin",
                f"cannot find the {pin.tool} version pin.",
                "update PINS in scripts/check_agent_rules.py to where the pin lives now.",
            )
            continue
        pinned = match.group(1)
        for doc in PIN_DOCS:
            for line_no, line in enumerate(
                (REPO_ROOT / doc).read_text(encoding="utf-8").splitlines(), 1
            ):
                for quoted in re.finditer(pin.doc_pattern, line, re.IGNORECASE):
                    if quoted.group(1) != pinned:
                        yield Finding(
                            f"{doc}:{line_no}",
                            "pin",
                            f"says {pin.tool} {quoted.group(1)}, but {pin.ci_file} pins {pinned}.",
                            "bump the pin and the docs together, to the same version.",
                        )


# --------------------------------------------------------------------------


def report(findings: list[Finding]) -> int:
    for finding in findings:
        print(finding.render())
    if findings:
        print(f"\n{len(findings)} finding(s). Each `Fix:` line says what to change.")
        return 1
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("base", nargs="?", default=MASTER)
    parser.add_argument(
        "--message-file", metavar="FILE", help="check only the commit message in FILE"
    )
    args = parser.parse_args(argv)

    if args.message_file:
        message = Path(args.message_file).read_text(encoding="utf-8")
        lines = message.splitlines()
        message = "\n".join(line for line in lines if not line.startswith("#"))
        return report(list(text_findings("commit message", message)))

    bases = merge_bases(args.base)
    findings = list(line_findings(added_lines(bases)))
    findings += file_findings(changed_paths(bases))
    for sha, message in commit_messages(bases):
        if sha not in EXEMPT_COMMITS:
            findings += text_findings(f"commit {sha[:8]}", message)
    findings += pin_findings()
    return report(findings)


if __name__ == "__main__":
    sys.exit(main())
