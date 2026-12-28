"""scripts/check_agent_rules.py: each rule fires on what it targets and on nothing else."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

import pytest

pytestmark = pytest.mark.fast

SCRIPTS = Path(__file__).resolve().parents[2] / "scripts"
if not (SCRIPTS / "check_agent_rules.py").is_file():
    pytest.skip("scripts/ not present (installed-package run)", allow_module_level=True)
sys.path.insert(0, str(SCRIPTS))
import check_agent_rules  # noqa: E402
from check_agent_rules import (  # noqa: E402
    file_findings,
    line_findings,
    pin_findings,
    text_findings,
)


def rules(path: str, *lines: str) -> list[str]:
    added = {path: list(enumerate(lines, start=1))}
    return [finding.rule for finding in line_findings(added)]


@pytest.mark.parametrize(
    "comment",
    [
        "  // It used to return 0 here.",
        "  // Previously this was a map.",
        "  // We now keep the flow in place.",
        "  // Added in this PR so the merge works.",
        "  // The cache was renamed to keep it apart.",
    ],
)
def test_history_comments_are_flagged_in_source(comment):
    assert rules("src/core/X.cpp", comment) == ["history-comment"]


@pytest.mark.parametrize(
    "line",
    [
        "  // The key is used to sort the modules.",
        "  // A value that gets used to seed the trial.",
        "  int usedTo = 0; // count of links",
        '  msg = "it used to fail"',
    ],
)
def test_present_tense_and_code_are_not_history(line):
    assert rules("src/core/X.cpp", line) == []


def test_history_rule_skips_tests_and_workflows():
    assert rules("test/python/test_x.py", "# It used to return 0.0 (#1234).") == []
    assert rules(".github/workflows/ci.yml", "# Runs on this PR.") == []


def test_issue_numbers_in_src_comments():
    assert rules("src/config/Config.h", "  int x; // see #1353") == [
        "issue-number-comment"
    ]
    assert rules("src/config/Config.h", "  int x; // see issue 664") == [
        "issue-number-comment"
    ]
    assert rules("src/config/Config.h", '  auto s = "#123";') == []


@pytest.mark.parametrize(
    "code",
    [
        "#include <optional>",
        "std::optional<int> x;",
        "void f(std::string_view s);",
        "if constexpr (N > 1) {",
        "auto [first, second] = pair;",
        "const auto& [key, value] : map) {",
        "[[nodiscard]] int f();",
        "inline constexpr int k = 1;",
        "namespace infomap::detail {",
    ],
)
def test_cxx17_in_src_and_cpp_tests(code):
    assert rules("src/core/X.h", code) == ["cxx14"]
    assert rules("test/cpp/test_x.cpp", code) == ["cxx14"]


def test_cxx17_rule_ignores_comments_and_other_languages():
    assert rules("src/core/X.h", "int x; // std::optional would be nicer") == []
    assert rules("interfaces/js/src/x.ts", "const [a, b] = pair;") == []


def test_cxx14_forms_pass():
    assert rules("src/core/X.h", "auto it = map.find(key);", "int a[3] = {};") == []


@pytest.mark.parametrize(
    ("path", "line"),
    [
        ("src/core/X.cpp", "  int x = f(); // NOLINT"),
        ("src/core/X.cpp", "  // NOLINTNEXTLINE"),
        ("scripts/x.py", "import foo  # noqa"),
        ("interfaces/python/src/infomap/x.py", "x = y  # type: ignore"),
        ("interfaces/python/src/infomap/x.py", "x = y  # pyright: ignore"),
    ],
)
def test_bare_suppressions(path, line):
    assert rules(path, line) == ["bare-suppression"]


@pytest.mark.parametrize(
    ("path", "line"),
    [
        ("src/core/X.cpp", "  int x = f(); // NOLINT(bugprone-foo): reason"),
        ("src/core/X.cpp", "  // NOLINTNEXTLINE(performance-bar)"),
        ("scripts/x.py", "import foo  # noqa: E402"),
        ("interfaces/python/src/infomap/x.py", "x = y  # type: ignore[attr-defined]"),
    ],
)
def test_named_suppressions_pass(path, line):
    assert rules(path, line) == []


def test_r6_methods_added_late():
    line = 'InfomapClass$set("public", "run2", function() NULL)'
    assert rules("interfaces/R/infomap/R/infomap.R", line) == ["r6-inline-methods"]


def test_unreleased_rows_in_result_changes_csv():
    row = "unreleased,1530,codelength,ninetriangles,why"
    assert rules("RESULT_CHANGES.csv", row.replace("unreleased", ",unreleased")) == [
        "result-changes-file"
    ]
    assert rules("result-changes/1530.csv", row) == []


def test_generated_and_vendored_files_are_skipped():
    assert rules("vendor/fmt/x.h", "auto [a, b] = p; // NOLINT") == []
    assert rules("interfaces/R/generated/infomap.R", "  # used to be here") == []


def generated_rules(*paths: str) -> list[str]:
    return [finding.rule for finding in file_findings(set(paths))]


def test_hand_edited_generated_files():
    assert generated_rules("interfaces/python/src/infomap/_options.py") == [
        "generated-file"
    ]
    assert generated_rules("interfaces/R/infomap/man/Infomap.Rd") == ["generated-file"]
    assert generated_rules("interfaces/R/generated/infomap.R") == ["generated-file"]


def test_regenerated_files_pass_with_their_source():
    assert (
        generated_rules(
            "interfaces/python/src/infomap/_options.py",
            "src/config/ParameterCatalog.cpp",
        )
        == []
    )
    assert (
        generated_rules(
            "interfaces/R/infomap/man/Infomap.Rd", "interfaces/R/infomap/R/infomap.R"
        )
        == []
    )


def test_changelog_only_with_a_release():
    assert generated_rules("CHANGELOG.md") == ["changelog"]
    assert generated_rules("CHANGELOG.md", ".release-please-manifest.json") == []


@pytest.mark.parametrize(
    "text",
    [
        "fix: x\n\nCo-Authored-By: Claude Opus <noreply@anthropic.com>",
        "fix: x\n\nClaude-Session: https://claude.ai/code/session_01",
        "Summary\n\n🤖 Generated with [Claude Code](https://claude.com/claude-code)",
        "Generated with Codex",
    ],
)
def test_agent_attribution(text):
    assert {finding.rule for finding in text_findings("x", text)} == {"agent-signature"}


@pytest.mark.parametrize(
    "text",
    [
        "fix: x\n\nCo-Authored-By: Daniel Edler <daniel@example.org>",
        "docs: explain how Claude Code users run make check",
        '<!-- claude-projects-attribution: {"github_login":"x"} -->\n\nSummary',
    ],
)
def test_human_coauthors_and_mentions_pass(text):
    assert list(text_findings("x", text)) == []


def test_only_the_listed_commits_may_have_agent_attribution(monkeypatch, capsys):
    listed = min(check_agent_rules.EXEMPT_COMMITS)
    message = "fix: x\n\nCo-Authored-By: Claude <noreply@anthropic.com>"
    monkeypatch.setattr(
        check_agent_rules,
        "commit_messages",
        lambda bases: [(listed, message), ("f" * 40, message)],
    )

    check_agent_rules.main(["HEAD"])

    out = capsys.readouterr().out
    assert "commit ffffffff: [agent-signature]" in out
    assert listed[:8] not in out


def test_docs_quote_the_ci_pins():
    assert [finding.render() for finding in pin_findings()] == []


def test_lines_and_commits_merged_in_from_master_are_not_the_branch_s_own(
    tmp_path, monkeypatch
):
    def git(*args: str) -> None:
        identity = ("-c", "user.name=t", "-c", "user.email=t@example.org")
        subprocess.run(["git", *identity, *args], check=True, cwd=tmp_path)

    def commit(name: str, *lines: str, message: str) -> None:
        with open(tmp_path / name, "a", encoding="utf-8") as file:
            file.writelines(f"{line}\n" for line in lines)
        git("add", name)
        git("commit", "-q", "-m", message)

    git("init", "-q", "-b", "master")
    commit("a.cpp", "int a;", message="start")
    git("switch", "-q", "-c", "feature")
    git("update-ref", "refs/remotes/origin/feature", "HEAD")
    git("switch", "-q", "master")
    commit("a.cpp", "int fromMaster;", message="on master")
    commit("b.cpp", "int onlyOnMaster;", message="on master too")
    git("update-ref", "refs/remotes/origin/master", "HEAD")
    git("switch", "-q", "feature")
    git("merge", "-q", "--no-ff", "-m", "merge master", "master")
    commit("a.cpp", "int own;", message="own")

    monkeypatch.setattr(check_agent_rules, "REPO_ROOT", tmp_path)
    bases = check_agent_rules.merge_bases("origin/feature")
    assert check_agent_rules.added_lines(bases) == {"a.cpp": [(3, "int own;")]}
    assert check_agent_rules.changed_paths(bases) == {"a.cpp"}
    messages = [body for _, body in check_agent_rules.commit_messages(bases)]
    assert [body.strip() for body in messages] == ["own", "merge master"]


def test_added_lines_do_not_depend_on_the_git_config(tmp_path, monkeypatch):
    def git(*args: str) -> str:
        identity = ("-c", "user.name=t", "-c", "user.email=t@example.org")
        return subprocess.run(
            ["git", *identity, *args],
            check=True,
            cwd=tmp_path,
            capture_output=True,
            text=True,
        ).stdout

    # Two ways to line these up: the algorithms keep different lines as unchanged.
    old = ["one();", "two();", "two();"]
    new = ["}", "two();", "one();"]
    file = tmp_path / "a.cpp"
    file.write_text("\n".join(old) + "\n", encoding="utf-8")
    git("init", "-q", "-b", "master")
    git("add", "a.cpp")
    git("commit", "-q", "-m", "start")
    file.write_text("\n".join(new) + "\n", encoding="utf-8")

    monkeypatch.setattr(check_agent_rules, "REPO_ROOT", tmp_path)
    plain, added = set(), []
    for algorithm in ("myers", "histogram"):
        git("config", "diff.algorithm", algorithm)
        plain.add(git("diff", "-U0", "HEAD"))
        added.append(check_agent_rules.added_lines(["HEAD"]))
    assert len(plain) == 2, "the example no longer tells the algorithms apart"
    assert added[0] == added[1]
