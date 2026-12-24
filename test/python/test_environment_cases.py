"""The same network, whatever the machine around it looks like.

A network file comes from an editor, a spreadsheet or a script on some
operating system, and Infomap runs inside a process that has its own locale,
environment variables and working directory. None of that is part of the
network, so none of it may change what is read or written.

Each case here varies one such thing and compares with the plain case: the
bytes around the text of a file (line endings, a byte order mark, blanks), the
path of the file, the locale of the process and its environment variables.
CI runs the file on Linux, Windows and macOS, which is where these differ.
"""

from __future__ import annotations

import locale
import os
import subprocess
import sys
import textwrap

import infomap
import pytest

pytestmark = pytest.mark.fast

# Weights in every way a program writes a float: plain, with an exponent in
# either case, and small enough that Python and R write an exponent themselves.
NETWORK = textwrap.dedent(
    """\
    *Vertices 4
    1 "Malmö"
    2 "東京"
    3 "c"
    4 "d"
    *Links
    1 2 1.5
    2 3 2.5e0
    3 1 0.5E1
    3 4 2.5e-07
    4 1 1
    """
)
LINK_LIST = "1 2 1.5\n2 3 2.5e0\n3 1 0.5E1\n3 4 2.5e-07\n4 1 1\n"
CLUSTERS = "# node module\n1 1\n2 1\n3 2\n4 2\n"

BOM = b"\xef\xbb\xbf"


def read(path, **options):
    result = infomap.run(
        str(path), silent=True, no_infomap=True, directed=True, **options
    )
    return (
        sorted(result.links()),
        sorted((node.node_id, node.module_id) for node in result.nodes()),
        dict(sorted(result.names.items())),
    )


def crlf(text: str) -> bytes:
    return text.replace("\n", "\r\n").encode()


FILE_FORMS = {
    "Windows line endings": crlf,
    "old Mac line endings": lambda text: text.replace("\n", "\r").encode(),
    "mixed line endings": lambda text: (
        text.replace("\n", "\r\n", 2).replace("\n", "\r", 3).encode()
    ),
    "byte order mark": lambda text: BOM + text.encode(),
    "byte order mark and Windows line endings": lambda text: BOM + crlf(text),
    "no final newline": lambda text: text.rstrip("\n").encode(),
    "blank lines at the end": lambda text: (text + "\n\n").encode(),
    "blanks at the line ends": lambda text: text.replace("\n", " \t\n").encode(),
    "tabs between the numbers": lambda text: "\n".join(
        line.replace(" ", "\t") if line[:1].isdigit() and '"' not in line else line
        for line in text.split("\n")
    ).encode(),
}


@pytest.mark.parametrize("text", [NETWORK, LINK_LIST], ids=["pajek", "link list"])
@pytest.mark.parametrize("form", FILE_FORMS)
def test_the_bytes_around_the_text_do_not_change_the_network(tmp_path, text, form):
    plain = tmp_path / "plain.net"
    plain.write_bytes(text.encode())
    varied = tmp_path / "varied.net"
    varied.write_bytes(FILE_FORMS[form](text))
    assert read(varied) == read(plain)


@pytest.mark.parametrize("form", FILE_FORMS)
def test_the_bytes_around_the_text_do_not_change_the_cluster_data(tmp_path, form):
    network = tmp_path / "plain.net"
    network.write_bytes(NETWORK.encode())
    plain = tmp_path / "plain.clu"
    plain.write_bytes(CLUSTERS.encode())
    varied = tmp_path / "varied.clu"
    varied.write_bytes(FILE_FORMS[form](CLUSTERS))
    expected = read(network, cluster_data=str(plain))
    assert {module for _, module in expected[1]} == {1, 2}
    assert read(network, cluster_data=str(varied)) == expected


@pytest.mark.parametrize(
    "name", ["nätverk.net", "東京.net", "a.b.c.net", "no_extension"]
)
def test_the_name_of_the_file_does_not_change_the_network(tmp_path, name):
    plain = tmp_path / "plain.net"
    plain.write_bytes(NETWORK.encode())
    directory = tmp_path / "målmapp"
    directory.mkdir()
    try:
        (directory / name).write_bytes(NETWORK.encode())
    except (OSError, UnicodeError):
        pytest.skip("the file system cannot hold this name")
    assert read(directory / name) == read(plain)


# What a child process prints: the network as read, and the tree as written.
CHILD = """
import locale, sys
import infomap
if len(sys.argv) > 3:
    locale.setlocale(locale.LC_ALL, sys.argv[3])
    assert locale.localeconv()["decimal_point"] == ","
result = infomap.run(sys.argv[1], silent=True, directed=True, seed=1)
print(sorted(result.links()))
print(result.codelength)
result.write_tree(sys.argv[2])
sys.stdout.flush()
for line in open(sys.argv[2], "rb"):
    if not line.startswith(b"#"):
        sys.stdout.buffer.write(line)
"""


def child(tmp_path, *arguments, env=None):
    network = tmp_path / "plain.net"
    network.write_bytes(LINK_LIST.encode())
    done = subprocess.run(
        [
            sys.executable,
            "-c",
            CHILD,
            str(network),
            str(tmp_path / "out.tree"),
            *arguments,
        ],
        capture_output=True,
        check=False,
        env=env,
        timeout=120,
    )
    assert done.returncode == 0, done.stderr.decode(errors="replace")
    return done.stdout


def comma_locale():
    """The name of an installed locale that writes decimals with a comma."""
    saved = locale.setlocale(locale.LC_ALL)
    try:
        for name in (
            "de_DE.UTF-8",
            "sv_SE.UTF-8",
            "fr_FR.UTF-8",
            "German_Germany",
            "de_DE",
        ):
            try:
                locale.setlocale(locale.LC_ALL, name)
            except locale.Error:
                continue
            if locale.localeconv()["decimal_point"] == ",":
                return name
    finally:
        locale.setlocale(locale.LC_ALL, saved)
    return None


def test_a_locale_with_a_decimal_comma_does_not_change_what_is_read_or_written(
    tmp_path,
):
    name = comma_locale()
    if name is None:
        pytest.skip("no locale with a decimal comma is installed")
    assert child(tmp_path, name) == child(tmp_path)


@pytest.mark.parametrize(
    "variable", ["OMP_NUM_THREADS", "INFOMAP_NUM_THREADS", "OMP_THREAD_LIMIT"]
)
@pytest.mark.parametrize("value", ["", "0", "-1", "abc", "1.5", "99999", " 2 "])
def test_a_thread_variable_of_any_value_does_not_change_the_result(
    tmp_path, variable, value
):
    assert child(tmp_path, env={**os.environ, variable: value}) == child(tmp_path)


def test_an_almost_empty_environment_does_not_change_the_result(tmp_path):
    # What the interpreter needs to start and to load the extension, and
    # nothing else. A sanitizer build loads only with its runtime preloaded.
    keep = (
        "SYSTEMROOT",
        "PATH",
        "PYTHONPATH",
        "VIRTUAL_ENV",
        "LD_LIBRARY_PATH",
        "LD_PRELOAD",
        "DYLD_INSERT_LIBRARIES",
        "ASAN_OPTIONS",
        "UBSAN_OPTIONS",
    )
    env = {key: os.environ[key] for key in keep if key in os.environ}
    assert child(tmp_path, env=env) == child(tmp_path)


def test_the_working_directory_does_not_change_the_result(tmp_path, monkeypatch):
    expected = child(tmp_path)
    elsewhere = tmp_path / "elsewhere"
    elsewhere.mkdir()
    monkeypatch.chdir(elsewhere)
    assert child(tmp_path) == expected
