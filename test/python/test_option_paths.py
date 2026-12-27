"""Path-typed engine options share the package-wide file-path contract.

The file-reading entry points accept ``str | os.PathLike`` and decode with
``os.fsdecode`` (#809). The path-typed *options* (``cluster_data``,
``meta_data``, the report JSON paths, ``trial_results``) travel to the engine
through the rendered argument string instead, so they need the same
acceptance, and a value with a blank in it is quoted when it is rendered so
that the engine reads it back whole.
"""

from __future__ import annotations

import os
from pathlib import Path

import infomap
import pytest
from infomap import Infomap, Options

pytestmark = pytest.mark.fast

_LINKS = [(1, 2), (1, 3), (2, 3), (3, 4), (4, 5), (4, 6), (5, 6)]


@pytest.fixture
def clu_file(tmp_path) -> Path:
    clu = tmp_path / "partition.clu"
    clu.write_text("# node module\n1 1\n2 1\n3 1\n4 2\n5 2\n6 2\n")
    return clu


def test_path_option_table_matches_the_catalog():
    from infomap._options import _OPTION_PATHS

    # The path-typed options, as declared ArgType::path in the C++ catalog.
    # A new path option lands here via make build-binding-options; update the
    # expectation when one is added.
    assert set(_OPTION_PATHS) == {
        "cluster_data",
        "meta_data",
        "timing_json",
        "summary_json",
        "manifest_json",
        "trial_results",
    }


def test_options_normalize_pathlike_to_str(clu_file, fspath_only):
    options = Options(cluster_data=fspath_only(clu_file))

    assert options.cluster_data == str(clu_file)


def test_options_normalize_bytes_to_str(clu_file):
    options = Options(cluster_data=os.fsencode(clu_file))

    assert options.cluster_data == str(clu_file)


def test_options_replace_normalizes_pathlike(clu_file, fspath_only):
    options = Options().replace(cluster_data=fspath_only(clu_file))

    assert options.cluster_data == str(clu_file)


def test_options_to_args_renders_the_real_path(clu_file, fspath_only):
    args = Options(cluster_data=fspath_only(clu_file)).to_args()

    assert str(clu_file) in args
    assert "not-the-path" not in args


def test_run_accepts_pathlike_cluster_data(clu_file, fspath_only):
    expected = infomap.run(_LINKS, cluster_data=str(clu_file), no_infomap=True)

    result = infomap.run(_LINKS, cluster_data=fspath_only(clu_file), no_infomap=True)

    assert result.modules() == expected.modules()


def test_infomap_constructor_accepts_pathlike_cluster_data(clu_file, fspath_only):
    im = Infomap(options={"cluster_data": fspath_only(clu_file), "no_infomap": True})
    im.add_links(_LINKS)
    result = im.run()

    expected = infomap.run(_LINKS, cluster_data=str(clu_file), no_infomap=True)
    assert result.modules() == expected.modules()


def test_infomap_run_accepts_pathlike_cluster_data(clu_file, fspath_only):
    im = Infomap()
    im.add_links(_LINKS)
    result = im.run(options={"cluster_data": fspath_only(clu_file), "no_infomap": True})

    expected = infomap.run(_LINKS, cluster_data=str(clu_file), no_infomap=True)
    assert result.modules() == expected.modules()


def test_non_path_option_value_rejected_with_option_name():
    with pytest.raises(TypeError, match="cluster_data"):
        Options(cluster_data=123)


def test_a_path_with_a_blank_is_quoted_when_rendered(tmp_path):
    clu = tmp_path / "my partition.clu"

    assert f'--cluster-data "{clu}"' in Options(cluster_data=str(clu)).to_args()


def test_an_out_name_with_a_blank_is_quoted_when_rendered():
    assert '--out-name "my results"' in Options(out_name="my results").to_args()


def test_a_quote_in_a_value_is_doubled_when_rendered():
    assert '--out-name "say ""hi"""' in Options(out_name='say "hi"').to_args()


def test_a_value_without_blanks_is_rendered_as_it_is():
    assert "--out-name results" in Options(out_name="results").to_args()


def test_a_path_with_a_blank_is_read_at_run(tmp_path, clu_file):
    spaced = tmp_path / "my partition.clu"
    spaced.write_text(clu_file.read_text())

    result = infomap.run(_LINKS, cluster_data=str(spaced), no_infomap=True)
    expected = infomap.run(_LINKS, cluster_data=str(clu_file), no_infomap=True)
    assert result.modules() == expected.modules()
    assert result.num_top_modules == 2


def test_a_value_that_looks_like_options_is_not_read_as_options(tmp_path, clu_file):
    # The whole text is the file name, so the run fails on a missing file
    # and "--two-level" is not taken as an option.
    with pytest.raises(Exception, match="--two-level"):
        infomap.run(_LINKS, cluster_data=f"{clu_file} --two-level", no_infomap=True)


def test_the_command_line_entry_takes_paths_with_blanks(tmp_path):
    import subprocess
    import sys

    network = tmp_path / "my net.net"
    network.write_text("".join(f"{a} {b}\n" for a, b in _LINKS))
    out = tmp_path / "out dir"
    out.mkdir()

    done = subprocess.run(
        [sys.executable, "-m", "infomap", str(network), str(out), "--silent", "--clu"],
        capture_output=True,
        text=True,
        check=False,
    )

    assert done.returncode == 0, done.stderr
    assert [path.name for path in out.iterdir()] == ["my net.clu"]
