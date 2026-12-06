#!/usr/bin/env python3
"""An interrupted run must leave an artifact that cannot pass for a complete one.

updateBestResult rewrites the tree after every improving trial, so a run killed partway
leaves a complete, well-formed best-of-k file. Its header recorded the requested
--num-trials and an elapsed time, but never how many trials had actually run, so a
pipeline collecting *.tree could not tell a 500-trial search from an aborted one. SIGTERM
-- SLURM time limits, `timeout`, preemption, the OOM killer -- was not handled at all
(#906).

Checks, for both SIGINT and SIGTERM:
  * the process shuts down through the cancellation seam before it ends, and then ends
    by the signal that interrupted it
  * the artifact's header reports fewer trials than were asked for

Ending by the signal is what lets the caller tell an interrupted run from a failed one:
a shell stops a script or a loop on Ctrl-C only when the child it waited for was itself
killed by SIGINT, and SIGTERM gets its own status instead of sharing SIGINT's 130. The
exit status no longer shows which way the process went down, so the message the seam
prints on its way out is what proves the shutdown happened.
"""

import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REQUESTED_TRIALS = 5000


def _write_network(path: Path) -> None:
    """A network big enough that 5000 trials cannot finish while we wait."""
    lines = ["*Vertices 400"]
    lines += [f'{i} "n{i}"' for i in range(1, 401)]
    lines.append("*Edges")
    for i in range(1, 401):
        for offset in (1, 2, 7):
            target = (i + offset - 1) % 400 + 1
            if target != i:
                lines.append(f"{i} {target}")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _trials_in_header(tree_path: Path) -> tuple[int, int] | None:
    for line in tree_path.read_text(encoding="utf-8").splitlines():
        if line.startswith("# trials "):
            parts = line.split()
            return int(parts[2]), int(parts[4])
        if not line.startswith("#"):
            break
    return None


# Printed by the command line once the cancelled run has unwound. A process the signal
# killed outright never gets to print it.
SHUTDOWN_MESSAGE = "Interrupted."


def _run_and_signal(
    binary: str, sig: int, work: Path, deliveries: int
) -> tuple[int, Path, bool, str]:
    out_dir = work / f"out_{sig}_{deliveries}"
    out_dir.mkdir()
    process = subprocess.Popen(
        [
            binary,
            str(work / "net.net"),
            str(out_dir),
            "--num-trials",
            str(REQUESTED_TRIALS),
            "--seed",
            "1",
            "--silent",
            "--tree",
        ],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
        text=True,
    )
    tree = out_dir / "net.tree"
    # Wait until at least one trial has been published, so there is an artifact to judge.
    deadline = time.time() + 60
    while time.time() < deadline and not tree.exists():
        if process.poll() is not None:
            break
        time.sleep(0.05)
    delivered = False
    if process.poll() is None:
        try:
            for _ in range(deliveries):
                process.send_signal(sig)
            delivered = True
        except ProcessLookupError:
            # The run finished between the poll above and this call. Reported back as
            # "not delivered" so the caller skips its checks instead of reading the
            # clean exit as a signal that was ignored.
            pass
    try:
        _, stderr = process.communicate(timeout=60)
    except subprocess.TimeoutExpired:
        process.kill()
        raise SystemExit(f"signal {sig} did not stop the run within 60 s") from None
    return process.returncode, tree, delivered, stderr


# ctest reports this return code as a skip rather than a pass.
SKIP_RETURN_CODE = 77


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print("usage: check_interrupted_artifact.py <infomap-binary>", file=sys.stderr)
        return 2
    binary = argv[1]

    if sys.platform == "win32":
        # Windows has no POSIX signal delivery: send_signal(SIGTERM) maps to
        # TerminateProcess, which the process cannot handle, so there is no clean
        # shutdown to test. Skipped rather than quietly passing.
        print("skipped: POSIX signal delivery only")
        return SKIP_RETURN_CODE

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        _write_network(work / "net.net")

        # Two deliveries at once are one request, not a second one: GNU timeout signals
        # its child and then the child's process group. A repeated signal kills a run
        # outright only after a pause, so this still has to go through the seam. The
        # kernel may merge the pair into one delivery; check_shell_contract.py holds
        # the case where it provably does not.
        cases = [(sig, n) for sig in (signal.SIGINT, signal.SIGTERM) for n in (1, 2)]
        for sig, deliveries in cases:
            code, tree, delivered, stderr = _run_and_signal(
                binary, sig, work, deliveries
            )

            if not delivered:
                # The whole budget finished before the signal could be sent. Nothing was
                # interrupted, so there is no artifact here that could be mistaken for a
                # complete run -- and reading the clean exit as "the signal was ignored"
                # would be a false failure on a fast machine.
                print(f"signal {sig}: the run finished before it could be interrupted")
                continue

            if code == 0:
                print(f"signal {sig} was ignored: the run exited 0", file=sys.stderr)
                return 1
            if SHUTDOWN_MESSAGE not in stderr:
                print(
                    f"signal {sig} killed the process outright (rc {code}, stderr "
                    f"{stderr!r}); it has to go through the cancellation seam so the "
                    "run can shut down cleanly",
                    file=sys.stderr,
                )
                return 1
            if code != -int(sig):
                print(
                    f"signal {sig}: the run shut down but exited {code}; it has to end "
                    f"by the signal (rc {-int(sig)}) so the caller can tell it was "
                    "interrupted",
                    file=sys.stderr,
                )
                return 1

            if not tree.exists():
                # Nothing published yet is a legitimate outcome on a fast machine; there
                # is then no artifact that could be mistaken for a complete one.
                print(f"signal {sig}: no artifact was published, nothing to confuse")
                continue

            header = _trials_in_header(tree)
            if header is None:
                print(
                    f"signal {sig}: the artifact's header has no '# trials N of M' line, "
                    "so it cannot be told apart from a complete run",
                    file=sys.stderr,
                )
                return 1
            ran, requested = header
            if requested != REQUESTED_TRIALS:
                print(
                    f"signal {sig}: header requested {requested}, expected {REQUESTED_TRIALS}",
                    file=sys.stderr,
                )
                return 1
            if ran >= requested:
                print(
                    f"signal {sig}: header claims {ran} of {requested} trials ran, but the "
                    "run was interrupted",
                    file=sys.stderr,
                )
                return 1
            print(
                f"signal {sig} x{deliveries}: rc {code}, artifact reports {ran} of "
                f"{requested} trials"
            )

    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
