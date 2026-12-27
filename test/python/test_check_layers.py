"""scripts/check_layers.py: reports includes that point upward, and entries that are out of date."""

from __future__ import annotations

import sys
from pathlib import Path

import pytest

pytestmark = pytest.mark.fast

SCRIPTS = Path(__file__).resolve().parents[2] / "scripts"
if not (SCRIPTS / "check_layers.py").is_file():
    pytest.skip("scripts/ not present (installed-package run)", allow_module_level=True)
sys.path.insert(0, str(SCRIPTS))
from check_layers import KNOWN, ORDER, check, includes, layer_of  # noqa: E402


def tree(tmp_path: Path, **files: str) -> dict[str, list[str]]:
    for name, text in files.items():
        path = tmp_path / name.replace("__", "/").replace("_h", ".h")
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    return includes(tmp_path)


def test_the_source_tree_follows_the_layers():
    problems, _ = check(includes(SCRIPTS.parent / "src"), KNOWN)
    assert problems == []


@pytest.mark.parametrize(
    ("path", "layer"),
    [
        ("utils/Log.h", "utilities"),
        ("flow/FlowCalculatorLinks.h", "flow"),
        ("io/Config.cpp", "settings"),
        ("io/InfomapError.h", "utilities"),
        ("network/StateNetwork.h", "network"),
        ("core/iterators/treeIterators.h", "tree"),
        ("core/InfomapBase.h", "search"),
        ("search/PartitionSearch.cpp", "search"),
        ("run/InfomapRun.cpp", "run"),
        ("elsewhere/New.h", None),
    ],
)
def test_layer_of(path, layer):
    assert layer_of(path) == layer
    assert layer is None or layer in ORDER


def test_an_include_may_point_down_but_not_up(tmp_path):
    graph = tree(
        tmp_path,
        utils__Log_h='#include "../io/Config.h"\n',
        io__Config_h='#include "../utils/Log.h"\n#include <vector>\n',
    )
    problems, upward = check(graph, set())
    assert upward == [("utils/Log.h", "io/Config.h")]
    assert len(problems) == 1
    assert "utilities may not include src/io/Config.h, which is settings" in problems[0]
    assert check(graph, set(upward))[0] == []


def test_a_known_include_that_is_gone_is_reported(tmp_path):
    graph = tree(tmp_path, utils__Log_h="", io__Config_h="")
    problems, _ = check(graph, {("utils/Log.h", "io/Config.h")})
    assert "no longer includes" in problems[0]


def test_a_file_without_a_layer_is_reported(tmp_path):
    problems, _ = check(tree(tmp_path, elsewhere__New_h=""), set())
    assert "belongs to no layer" in problems[0]
