import inspect
import os
import select
import shlex
import subprocess
import sys
import time

import infomap as infomap_module
import pytest
from infomap._bindings import InfomapWrapper
from infomap._options import TYPED_PARAMETER_WARNING

pytestmark = pytest.mark.fast


def test_construct_args_renders_expected_cli_flags():
    args = infomap_module._construct_args(
        args="--existing",
        no_infomap=True,
        no_file_output=True,
        output=["json", "tree"],
        recorded_teleportation=True,
        variable_markov_time=True,
        variable_markov_damping=0.42,
        verbosity_level=3,
    )

    assert shlex.split(args) == [
        "--existing",
        "--no-infomap",
        "--no-file-output",
        "--silent",
        "-vvv",
        "--output",
        "json,tree",
        "--recorded-teleportation",
        "--variable-markov-time",
        "--variable-markov-damping",
        "0.42",
    ]


def test_construct_args_deduplicates_no_self_links():
    # pytest.deprecated_call would pass too -- pytest 9.1 accepts FutureWarning
    # alongside the two Deprecation categories -- but it matches any of the three,
    # so it cannot tell the tiers apart. Naming the tier is the point here (#915).
    with pytest.warns(
        TYPED_PARAMETER_WARNING,
        match="include_self_links is deprecated, use no_self_links to exclude self-links",
    ):
        args = infomap_module._construct_args(
            include_self_links=False,
            no_self_links=True,
        )

    tokens = shlex.split(args)
    assert tokens.count("--no-self-links") == 1


@pytest.mark.filterwarnings("ignore::infomap._options.LEGACY_SURFACE_WARNING")
def test_run_forwards_variable_markov_options(monkeypatch):
    # Deliberately forwards advanced-tier engine kwargs through the stateful
    # run() to assert they reach the engine; the legacy-tier warning is expected.
    captured = {"kwargs": []}
    im = infomap_module.Infomap(silent=True)

    def fake_construct_args(args=None, **kwargs):
        captured["kwargs"].append(kwargs)
        return "--synthetic"

    def fake_run(self, args):
        captured["rendered_args"] = args
        return args

    monkeypatch.setattr(infomap_module, "_construct_args", fake_construct_args)
    monkeypatch.setattr(InfomapWrapper, "run", fake_run)

    result = im.run(variable_markov_time=True, variable_markov_damping=0.25)

    # run() now returns a Result; the rendered args are still forwarded to the
    # engine's run().
    assert isinstance(result, infomap_module.Result)
    assert captured["rendered_args"] == "--synthetic"
    # The options of the run, and those of the instance for its new engine
    options, instance_options = captured["kwargs"]
    assert options["variable_markov_time"] is True
    assert options["variable_markov_damping"] == 0.25
    assert instance_options["variable_markov_time"] is False


def test_construct_args_renders_variable_markov_min_scale():
    args = infomap_module._construct_args(variable_markov_min_scale=0.5)

    assert shlex.split(args) == ["--silent", "--variable-markov-min-scale", "0.5"]


def test_infomap_facade_signatures_match_options():
    option_fields = set(infomap_module.InfomapOptions.__dataclass_fields__)
    init_params = set(inspect.signature(infomap_module.Infomap.__init__).parameters)
    run_params = set(inspect.signature(infomap_module.Infomap.run).parameters)

    assert "completion" not in option_fields
    assert option_fields <= init_params - {"self", "args"}
    assert option_fields <= run_params - {"self", "args", "initial_partition"}


def test_no_file_output_runs_without_output_directory(make_infomap, load_graph_fixture):
    # no_file_output is inert on the library surface (files come from the
    # Result / Network writers), so it warns -- but the run still succeeds.
    with pytest.warns(UserWarning, match="no_file_output"):
        im = make_infomap(no_file_output=True)
    load_graph_fixture(im, "twotriangles_unweighted.edges")

    im.run()

    assert im.num_top_modules == 2


def test_cli_without_arguments_exits_without_traceback():
    result = subprocess.run(
        [sys.executable, "-m", "infomap"],
        capture_output=True,
        text=True,
        check=False,
    )

    assert result.returncode == 1
    # The usage hint is part of the diagnostic: on stderr with the error, not on
    # stdout where it would end up in whatever reads the output.
    assert "Usage: Infomap network_file out_directory [options]." in result.stderr
    assert "Error: Missing required arguments." in result.stderr
    assert result.stdout == ""
    assert "Traceback" not in result.stderr


@pytest.mark.skipif(sys.platform == "win32", reason="FIFOs and line buffering")
def test_cli_log_reaches_a_pipe_while_the_run_is_going(tmp_path):
    # The engine logs through C stdio, which buffers a stdout that is not a terminal
    # by the block: through `| tee` or a batch log the console script showed nothing
    # until the run ended, and lost its log if it was killed. The network here is a
    # FIFO nobody writes to, so the run prints its header and then blocks for good --
    # a header that is still in a block buffer never arrives.
    fifo = tmp_path / "blocked.net"
    os.mkfifo(fifo)
    # PYTHONUNBUFFERED makes the interpreter unbuffer C stdout itself, which would
    # let this pass whatever the engine does.
    env = {k: v for k, v in os.environ.items() if k != "PYTHONUNBUFFERED"}
    process = subprocess.Popen(
        [
            sys.executable,
            "-m",
            "infomap",
            str(fifo),
            str(tmp_path / "out"),
            "--no-file-output",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        bufsize=0,
        env=env,
    )
    received = b""
    try:
        deadline = time.monotonic() + 30
        while b"Infomap v" not in received:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            readable, _, _ = select.select([process.stdout], [], [], remaining)
            if not readable:
                break
            chunk = os.read(process.stdout.fileno(), 65536)
            if not chunk:
                break
            received += chunk
        still_running = process.poll() is None
    finally:
        process.kill()
        process.communicate()

    assert b"Infomap v" in received, f"nothing reached the pipe in 30 s: {received!r}"
    assert still_running, "the run ended instead of blocking on its input"


def test_cli_help_exits_without_traceback():
    result = subprocess.run(
        [sys.executable, "-m", "infomap", "--help"],
        capture_output=True,
        text=True,
        check=False,
    )

    assert result.returncode == 0
    assert "Usage:" in result.stdout
    assert "Traceback" not in result.stderr


@pytest.mark.parametrize(
    ("shell", "expected"),
    [
        ("bash", "complete -F _infomap_completion Infomap infomap"),
        ("zsh", "#compdef Infomap infomap"),
    ],
)
def test_cli_completion_exits_without_traceback(shell, expected):
    result = subprocess.run(
        [sys.executable, "-m", "infomap", "--completion", shell],
        capture_output=True,
        text=True,
        check=False,
    )

    assert result.returncode == 0
    assert expected in result.stdout
    assert "--completion" in result.stdout
    assert "--flow-model" in result.stdout
    assert "--print-json-parameters" not in result.stdout
    assert "Traceback" not in result.stderr


def test_cli_completion_invalid_shell_exits_without_traceback():
    result = subprocess.run(
        [sys.executable, "-m", "infomap", "--completion", "fish"],
        capture_output=True,
        text=True,
        check=False,
    )

    assert result.returncode == 1
    assert "Unsupported completion shell 'fish'" in result.stderr
    assert "Traceback" not in result.stderr


def test_pretty_warns_when_passed_explicitly():
    # Named rather than pytest.deprecated_call, which accepts FutureWarning too on
    # pytest 9.1 and so cannot tell the tiers apart -- the same reason as the note
    # on test_construct_args_deduplicates_no_self_links above (#915).
    with pytest.warns(
        TYPED_PARAMETER_WARNING, match="pretty is deprecated and has no effect"
    ):
        infomap_module.Infomap(silent=True, pretty=True)

    im = infomap_module.Infomap(silent=True)
    im.add_link(0, 1)
    with pytest.warns(
        TYPED_PARAMETER_WARNING, match="pretty is deprecated and has no effect"
    ):
        im.run(pretty=False)


def test_pretty_warning_points_at_caller_through_the_functional_path():
    """The `pretty` warning names the user's line, not an internal frame.

    ``infomap.run(graph, pretty=True)`` reaches the same generated body through
    ``_run.run`` building ``Infomap(**resolved)``, so the fixed ``stacklevel=2``
    this used to carry attributed the warning to ``_run.py`` -- an internal line
    the caller cannot act on, and one every filter now shows since the tier moved
    to ``TYPED_PARAMETER_WARNING`` (#915). The direct call is asserted alongside
    it because a computed stacklevel has to keep that case right too.
    """
    import warnings

    nx = pytest.importorskip("networkx")
    graph = nx.Graph([(1, 2), (2, 3), (3, 1)])

    with warnings.catch_warnings(record=True) as caught:
        warnings.simplefilter("always")
        infomap_module.run(graph, pretty=True, silent=True)
    functional = [w for w in caught if "pretty is deprecated" in str(w.message)]
    assert functional, "expected a pretty warning from the functional path"
    assert functional[0].filename == __file__

    with warnings.catch_warnings(record=True) as caught:
        warnings.simplefilter("always")
        infomap_module.Infomap(silent=True, pretty=True)
    direct = [w for w in caught if "pretty is deprecated" in str(w.message)]
    assert direct, "expected a pretty warning from the direct constructor"
    assert direct[0].filename == __file__


def test_include_self_links_warning_points_at_caller():
    import warnings

    with warnings.catch_warnings(record=True) as caught:
        warnings.simplefilter("always")
        infomap_module.Infomap(silent=True, include_self_links=True)

    matching = [w for w in caught if "include_self_links" in str(w.message)]
    assert matching, "expected an include_self_links warning"
    assert issubclass(matching[0].category, TYPED_PARAMETER_WARNING)
    assert matching[0].filename == __file__
