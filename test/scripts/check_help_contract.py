#!/usr/bin/env python3

import subprocess
import sys


def run(cli, *args):
    return subprocess.run(
        [cli, *args],
        check=True,
        capture_output=True,
        text=True,
    ).stdout


def assert_ordered(output: str, needles: list[str]) -> None:
    position = -1
    for needle in needles:
        next_position = output.find(needle)
        assert next_position > position, f"Expected {needle!r} after offset {position}"
        position = next_position


def version_features(output: str) -> set[str]:
    for line in output.splitlines():
        prefix = "Features: "
        if line.startswith(prefix):
            return set(line[len(prefix) :].replace(",", " ").split())
    return set()


def main() -> int:
    cli = sys.argv[1]

    standard = run(cli, "--help")
    version = run(cli, "--version")
    assert "Usage:\n        Infomap network_file out_directory [options]" in standard
    assert "[network_file]" in standard
    assert "[out_directory]" in standard
    # The input format and the machine-readable outputs are stated where a
    # first-time reader looks: next to the two positional arguments.
    assert "'source target [weight]'" in standard
    assert "-o json" in standard
    assert "--summary-json -" in standard
    assert (
        "Exit status\n-----------\n"
        "  0 on success, 1 for invalid arguments, 2 when input cannot be read "
        "or parsed or holds no nodes, 3 when output cannot be written, 7 for an "
        "internal error.\n"
        "  An interrupted run ends by the signal that interrupted it, which a "
        "shell reports as 130 for SIGINT (Ctrl-C) and 143 for SIGTERM. On "
        "Windows it exits with 130.\n"
    ) in standard
    assert "--print-json-parameters" in standard
    assert "--flow-model <option>" in standard
    assert "--num-trials <integer>" in standard
    assert "--parallel-trials" not in standard
    assert "--skip-adjust-bipartite-flow" not in standard
    assert "--teleportation-probability" not in standard
    assert "--output <list>" not in standard
    assert "--test-feature" not in standard
    assert_ordered(
        standard,
        [
            "About\n-----",
            "Input\n-----",
            "Algorithm\n---------",
            "Accuracy\n--------",
            "Output\n------",
            "Exit status\n-----------",
        ],
    )

    advanced = run(cli, "-hh")
    has_test_feature = "--test-feature" in advanced
    assert "--skip-adjust-bipartite-flow" in advanced
    assert "--teleportation-probability <probability>" in advanced
    assert "--output <list>" in advanced
    assert "--include-self-links" in advanced
    assert "--print-json-parameters" in advanced
    assert "--parallel-trials" in advanced
    if has_test_feature:
        assert "test-feature" in version_features(version)
    else:
        assert "test-feature" not in version_features(version)
    assert_ordered(
        advanced,
        [
            "--weight-threshold <number>",
            "--include-self-links",
            "--no-self-links",
            "--node-limit <integer>",
        ],
    )
    assert_ordered(
        advanced,
        [
            "--flow-model <option>",
            "--directed",
            "--recorded-teleportation",
            "--teleportation-probability <probability>",
        ],
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
