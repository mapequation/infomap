"""Cooperative interruption of a running Infomap (issue #412).

The C++ seam is covered by the native tests; here we verify the Python host
bridges end to end with a REAL SIGINT delivered to a subprocess:

- the OO API (``Infomap().run()``) surfaces ``KeyboardInterrupt`` mid-run,
  instead of queueing it until the (otherwise non-interruptible) C call returns;
- the pip console-script entry (``infomap:main``) prints "Interrupted." and then
  ends by the signal, as the native command line does, for SIGINT and for
  SIGTERM.

Signal delivery is POSIX-specific, so these are skipped on Windows; the bridges
themselves still compile and run there.

Robustness: the child runs an effectively unbounded number of trials, so it
cannot finish before the signal — a "completed" outcome therefore means the
interrupt was IGNORED (a real failure), never just "the machine was fast".
A broken interrupt instead shows up as the 30s communicate() timeout.
"""

import signal
import subprocess
import sys
import time

import pytest

pytestmark = pytest.mark.fast

# Large trial cap so the run is still going when the signal lands; a working
# interrupt stops it in well under a second regardless of the cap.
_TRIALS = "100000"


def _write_clustered_network(path, clusters=1500):
    """A network of `clusters` weakly-linked 4-cliques (link-list format)."""
    lines = []
    for c in range(clusters):
        base = c * 4 + 1
        nodes = [base + i for i in range(4)]
        for i in range(4):
            for j in range(i + 1, 4):
                lines.append(f"{nodes[i]} {nodes[j]}")
        if c > 0:
            lines.append(f"{base} {base - 4}")
    path.write_text("\n".join(lines) + "\n")


# Reads the network file in argv[1], prints READY, then runs. Exit codes:
# 42 = KeyboardInterrupt (expected), 0 = completed (interrupt ignored), 43 = other.
_OO_CHILD = f"""
import sys, infomap
im = infomap.Infomap("--silent --num-trials {_TRIALS} --no-file-output --seed 1")
im.read_file(sys.argv[1])
print("READY", flush=True)
try:
    im.run()
    print("COMPLETED")
except KeyboardInterrupt:
    print("KEYBOARDINTERRUPT")
    sys.exit(42)
except BaseException as exc:  # noqa: BLE001
    print("OTHER", type(exc).__name__)
    sys.exit(43)
"""

# Drives the pip console-script entry (infomap:main) without needing it on PATH.
_CLI_CHILD = "import sys; from infomap import main; sys.exit(main())"


def _run_until_ready_then_sigint(argv, *, want_ready, sig=signal.SIGINT):
    """Launch argv, optionally wait for a READY line, send `sig` ~1s in, return
    (returncode, stdout, stderr, seconds_after_signal)."""
    proc = subprocess.Popen(
        argv,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    out = ""
    try:
        if want_ready:
            assert proc.stdout.readline().strip() == "READY"
        else:
            time.sleep(0.3)  # let process startup + network read finish
        time.sleep(1.0)  # let the run get well underway
        signaled_at = time.time()
        proc.send_signal(sig)
        out, err = proc.communicate(timeout=30)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.communicate()
    return proc.returncode, out, err, time.time() - signaled_at


@pytest.mark.skipif(sys.platform == "win32", reason="POSIX SIGINT delivery")
def test_sigint_raises_keyboardinterrupt_during_run(tmp_path):
    net = tmp_path / "net.txt"
    _write_clustered_network(net)

    code, out, _err, elapsed = _run_until_ready_then_sigint(
        [sys.executable, "-c", _OO_CHILD, str(net)], want_ready=True
    )

    assert code != 0, f"run completed without raising — interrupt was ignored ({out!r})"
    assert code != 43, f"run raised the wrong exception type ({out!r})"
    assert code == 42, (code, out)
    assert "KEYBOARDINTERRUPT" in out, out
    assert elapsed < 20, f"took {elapsed:.1f}s to unwind after the signal"


def _cli_argv(child, net, out_dir):
    return [
        sys.executable,
        "-c",
        child,
        str(net),
        str(out_dir),
        "--silent",
        "-N",
        _TRIALS,
        "--seed",
        "1",
    ]


@pytest.mark.skipif(sys.platform == "win32", reason="POSIX signal delivery")
@pytest.mark.parametrize("signame", ["SIGINT", "SIGTERM"])
def test_cli_main_shuts_down_then_ends_by_the_signal(tmp_path, signame):
    sig = getattr(signal, signame)
    net = tmp_path / "net.txt"
    _write_clustered_network(net)

    code, _out, err, elapsed = _run_until_ready_then_sigint(
        _cli_argv(_CLI_CHILD, net, tmp_path / "out"), want_ready=False, sig=sig
    )

    # main() catches the propagated KeyboardInterrupt and leaves like the native
    # CLI. The message is what shows the run shut down first: a process the signal
    # killed outright never prints it, which is what SIGTERM used to do here, and
    # neither does one that died on a traceback. Only then does it end by the
    # signal, which is what lets a shell stop the script or loop around it; 130
    # would read as "handled it", and would not tell SIGTERM from SIGINT.
    assert code != 0, f"the signal was ignored; stderr={err!r}"
    assert "Interrupted." in err, err
    assert "Traceback" not in err, err
    assert code == -sig, f"expected a {signame} death, got {code}; {err!r}"
    assert elapsed < 20, f"took {elapsed:.1f}s to unwind after the signal"


# As _CLI_CHILD, but the caller has already told the process to ignore SIGTERM.
_CLI_CHILD_IGNORING_SIGTERM = (
    "import signal, sys; from infomap import main; "
    "signal.signal(signal.SIGTERM, signal.SIG_IGN); sys.exit(main())"
)


@pytest.mark.skipif(sys.platform == "win32", reason="POSIX signal delivery")
def test_cli_main_leaves_an_ignored_sigterm_ignored(tmp_path):
    net = tmp_path / "net.txt"
    _write_clustered_network(net)
    proc = subprocess.Popen(
        _cli_argv(_CLI_CHILD_IGNORING_SIGTERM, net, tmp_path / "out"),
        stderr=subprocess.PIPE,
        text=True,
    )
    try:
        time.sleep(1.3)  # startup and the first trials, as in the helper above
        proc.send_signal(signal.SIGTERM)
        time.sleep(1.0)  # far longer than a run takes to notice a signal
        still_running = proc.poll() is None
        proc.send_signal(signal.SIGINT)
        _out, err = proc.communicate(timeout=30)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.communicate()

    # main() takes SIGTERM over only from its default. Whoever set it to be
    # ignored, a wrapper or a host application, decided that for this process.
    assert still_running, f"SIGTERM stopped the run: {proc.returncode}; {err!r}"
    assert proc.returncode == -signal.SIGINT, (proc.returncode, err)
    assert "Interrupted." in err, err


def test_cli_main_hands_sigterm_back_when_the_run_is_over(monkeypatch):
    import infomap

    # In a process that goes on after main() returns, the handler main() used
    # for its own run must not stay behind: its KeyboardInterrupt would then be
    # raised in whatever the caller does next.
    before = signal.getsignal(signal.SIGTERM)
    monkeypatch.setattr(sys, "argv", ["infomap", "--version"])

    assert infomap.main() == 0
    assert signal.getsignal(signal.SIGTERM) == before
