#!/usr/bin/env python3
"""The command line has to behave like any other process in a shell pipeline.

These are properties of the process rather than of the algorithm, and each was wrong
without any test noticing, because the suite reads the files a run writes and not how
the process around them behaves.

Checks:
  * the log reaches a pipe line by line while the run is still going
  * a signal repeated after a pause stops a run that has not reached a checkpoint,
    while the same signal delivered twice in quick succession is still one request
  * a run whose stdout cannot be written fails instead of exiting 0 with the output gone
  * a rejected command line puts its whole diagnostic on stderr and nothing on stdout
"""

import os
import select
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

# First line of the run log. InfomapBase::run() prints it after the command line has
# installed its signal handlers and before it opens the network file.
LOG_HEADER = b"Infomap v"


def _start_blocked_on_input(binary: str, work: Path) -> subprocess.Popen:
    """Start a run that stops making progress at a known point, for as long as needed.

    The network file is a FIFO nobody writes to, so the run prints its header and then
    blocks opening its input. That is a state no timing can race: the run has started,
    it has not finished, and it produces nothing more until the test lets it.
    """
    fifo = work / "blocked.net"
    if not fifo.exists():
        os.mkfifo(fifo)
    return subprocess.Popen(
        [binary, str(fifo), str(work / "out"), "--no-file-output"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        bufsize=0,
    )


def _read_until(stream, needle: bytes, timeout: float) -> bytes:
    """What arrives on the pipe until `needle` shows up, the pipe closes or time runs out."""
    received = b""
    deadline = time.monotonic() + timeout
    while needle not in received:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        readable, _, _ = select.select([stream], [], [], remaining)
        if not readable:
            break
        chunk = os.read(stream.fileno(), 65536)
        if not chunk:
            break
        received += chunk
    return received


def _stop(process: subprocess.Popen) -> None:
    if process.poll() is None:
        process.kill()
    process.communicate()


def check_log_is_line_buffered(binary: str, work: Path) -> str | None:
    # stdio buffers a stdout that is not a terminal by the block, so through a pipe the
    # header stayed in the process until the run ended. Blocked on its input, the run
    # never ends, and a block-buffered header never arrives.
    process = _start_blocked_on_input(binary, work)
    try:
        received = _read_until(process.stdout, LOG_HEADER, timeout=20)
        still_running = process.poll() is None
    finally:
        _stop(process)
    if LOG_HEADER not in received:
        return (
            "the log did not reach a piped stdout while the run was going: got "
            f"{received!r} in 20 s. It has to be flushed line by line, or `| tee` and "
            "batch logs show nothing until the run ends and lose everything if it is "
            "killed"
        )
    if not still_running:
        return (
            "the run ended instead of blocking on its input; the check proved nothing"
        )
    return None


def check_repeated_signal_stops_a_blocked_run(binary: str, work: Path) -> str | None:
    # Cancellation is cooperative, so a run that is not at a checkpoint keeps going
    # after Ctrl-C, and the handler stayed installed, so pressing it again did nothing.
    # Blocked on its input the run never reaches a checkpoint at all.
    process = _start_blocked_on_input(binary, work)
    try:
        # The header is printed after the handlers are installed, so a signal sent
        # from here on reaches the handler and not the default action.
        if LOG_HEADER not in _read_until(process.stdout, LOG_HEADER, timeout=20):
            return "the run never printed its header, so it cannot be signalled safely"

        # One request, delivered twice: GNU timeout signals the child and then its
        # process group. It must not count as the user insisting. timeout's pair is
        # microseconds apart and the kernel usually merges it into one delivery; the
        # short pause here guarantees two, which is the case that needs the guard.
        process.send_signal(signal.SIGINT)
        time.sleep(0.1)
        process.send_signal(signal.SIGINT)
        time.sleep(0.4)
        if process.poll() is not None:
            return (
                "a signal delivered twice within 0.1 s ended the run (rc "
                f"{process.returncode}) instead of waiting for the cooperative "
                "shutdown; `timeout` sends every signal twice"
            )

        # Well past the one-second window: now it is a second request.
        time.sleep(1.0)
        process.send_signal(signal.SIGINT)
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            return (
                "a second SIGINT 1.5 s after the first did not stop a run that was "
                "not at a checkpoint; it has to kill the process"
            )
        if process.returncode != -int(signal.SIGINT):
            return (
                f"the repeated SIGINT ended the run with rc {process.returncode}; it "
                f"has to die by the signal (rc {-int(signal.SIGINT)})"
            )
    finally:
        _stop(process)
    return None


def _run_with_broken_stdout(binary: str, work: Path, *args: str):
    """Run to completion with a stdout every write to which fails.

    The write end of a pipe whose read end is closed, with SIGPIPE ignored so the
    write returns an error instead of killing the process. A service manager or a
    parent that ignores SIGPIPE leaves a process in the same position, and so does a
    full disk; this is the variant that needs no /dev/full.
    """
    network = work / "triangles.net"
    network.write_text("1 2\n2 3\n3 1\n3 4\n4 5\n5 6\n6 4\n", encoding="utf-8")
    read_end, write_end = os.pipe()
    os.close(read_end)
    try:
        return subprocess.run(
            [binary, str(network), str(work / "out"), *args],
            stdout=write_end,
            stderr=subprocess.PIPE,
            text=True,
            # Python ignores SIGPIPE itself; keep it ignored in the child.
            restore_signals=False,
            timeout=60,
            check=False,
        )
    finally:
        os.close(write_end)


def check_stdout_write_failure_is_an_error(binary: str, work: Path) -> str | None:
    cases = {
        "the summary report": ("--silent", "--summary-json", "-"),
        "the log": (),
        "the help text": ("--help",),
    }
    for what, args in cases.items():
        result = _run_with_broken_stdout(binary, work, *args)
        if result.returncode != 3 or "standard output" not in result.stderr:
            return (
                f"{what} could not be written to stdout, and the run exited "
                f"{result.returncode} with stderr {result.stderr!r}; it has to exit 3 "
                "(output error) and say so"
            )
    return None


def check_rejected_command_line_keeps_stdout_clean(
    binary: str, work: Path
) -> str | None:
    # The error went to stderr while the version and usage lines that explain it
    # went to stdout: two stray lines for whatever consumed the output, and a
    # captured error without its hint.
    rejected = [binary, str(work / "net.net"), str(work / "out"), "--bogus-flag"]
    result = subprocess.run(rejected, capture_output=True, text=True, check=False)
    if result.returncode != 1:
        return f"a rejected option exited {result.returncode}, expected 1"
    if result.stdout:
        return f"a rejected command line wrote to stdout: {result.stdout!r}"
    for needle in ("Usage: Infomap", "Error: Unrecognized option: '--bogus-flag'"):
        if needle not in result.stderr:
            return f"stderr lacks {needle!r}: {result.stderr!r}"

    # --silent mutes the hint, as it did on stdout. The error is not console output.
    result = subprocess.run(
        [*rejected, "--silent"], capture_output=True, text=True, check=False
    )
    if result.stdout or "Usage:" in result.stderr or "Error:" not in result.stderr:
        return (
            "with --silent only the error line belongs on stderr: stdout "
            f"{result.stdout!r}, stderr {result.stderr!r}"
        )
    return None


# Process behaviour the command line only has on POSIX: signal delivery, line
# buffering, and the FIFOs and broken pipes these checks build their cases from.
POSIX_CHECKS = (
    check_log_is_line_buffered,
    check_repeated_signal_stops_a_blocked_run,
    check_stdout_write_failure_is_an_error,
)

PORTABLE_CHECKS = (check_rejected_command_line_keeps_stdout_clean,)


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print("usage: check_shell_contract.py <infomap-binary>", file=sys.stderr)
        return 2
    binary = argv[1]

    checks = PORTABLE_CHECKS
    if sys.platform == "win32":
        print("skipped: the POSIX process checks")
    else:
        checks = POSIX_CHECKS + PORTABLE_CHECKS

    failures = []
    for check in checks:
        with tempfile.TemporaryDirectory() as tmp:
            failure = check(binary, Path(tmp))
        if failure is None:
            print(f"{check.__name__}: ok")
        else:
            failures.append(f"{check.__name__}: {failure}")

    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
