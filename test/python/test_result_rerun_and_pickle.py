"""A ``Result`` outlives the run that produced it.

The C++ result tree is rebuilt on every run, so a ``Result`` copies the
engine's node tables right before its engine runs again, and when it is
pickled. From then on it answers from the copy. These tests hold the copy to
the live engine's own answers, at every level and for both kinds of node, and
pin down what does not survive: the walks over the live engine.
"""

from __future__ import annotations

import copy
import pickle
import subprocess
import sys
from collections.abc import Callable
from dataclasses import dataclass
from typing import Any

import infomap
import pytest
from infomap import Infomap, Network, NetworkParseError, StaleResultError, datasets

pytestmark = pytest.mark.fast

# Three triangles in a chain.
_LINKS = [
    (1, 2),
    (2, 3),
    (3, 1),
    (3, 4),
    (4, 5),
    (5, 6),
    (6, 4),
    (6, 7),
    (7, 8),
    (8, 9),
    (9, 7),
]

# A tree of uneven depth for those nodes: one top module with two submodules,
# and one that holds its nodes directly. Read with no_infomap, so the engine
# keeps the hierarchy as written, whatever its search would have found.
_RAGGED_TREE = """\
# path flow name node_id
1:1:1 0.1 "1" 1
1:1:2 0.1 "2" 2
1:1:3 0.1 "3" 3
1:2:1 0.1 "4" 4
1:2:2 0.1 "5" 5
1:2:3 0.1 "6" 6
2:1 0.1 "7" 7
2:2 0.1 "8" 8
2:3 0.1 "9" 9
"""

# The same shape over the six state nodes of datasets.states(). The two state
# nodes of physical node 1 share a module, so the physical view merges them and
# has one row less than the state view.
_RAGGED_STATE_TREE = """\
# path flow name state_id node_id
1:1:1 0.1 "i" 1 1
1:1:2 0.1 "i" 4 1
1:2:1 0.1 "j" 2 2
1:2:2 0.1 "k" 3 3
2:1 0.1 "l" 5 4
2:2 0.1 "m" 6 5
"""


def _chain() -> Network:
    net = Network()
    net.add_links(_LINKS)
    return net


def _with_isolated_nodes() -> Network:
    net = Network()
    net.add_node(1)
    net.add_node(2)
    net.add_link(3, 4)
    return net


def _stateful_engine() -> Infomap:
    im = Infomap(silent=True)
    im.add_links(_LINKS)
    return im


@dataclass(frozen=True)
class _Case:
    engine: Callable[[], Any]
    tree: str | None = None
    two_level: bool = False

    def run(self, engine, tmp_path):
        options: dict[str, Any] = {"two_level": self.two_level}
        if self.tree is not None:
            path = tmp_path / "hierarchy.tree"
            # The same tree is written once: provenance() records the file's mtime,
            # so a rewrite in the next second would make two equal runs differ.
            if not path.exists() or path.read_text() != self.tree:
                path.write_text(self.tree)
            options.update(cluster_data=str(path), no_infomap=True)
        return engine.run(seed=1, **options)


_CASES = {
    "two-level": _Case(datasets.two_triangles),
    "hierarchy": _Case(datasets.nine_triangles),
    "hierarchy-cut-to-two-levels": _Case(datasets.nine_triangles, two_level=True),
    "ragged-tree": _Case(_chain, _RAGGED_TREE),
    "isolated-nodes": _Case(_with_isolated_nodes),
    "multilayer": _Case(datasets.multilayer),
    "state-network": _Case(datasets.states),
    "ragged-state-tree": _Case(datasets.states, _RAGGED_STATE_TREE),
    "infomap-engine": _Case(_stateful_engine),
}
_cases = pytest.mark.parametrize("case", _CASES.values(), ids=_CASES.keys())


def _or_error(read, *args, **kwargs):
    try:
        return read(*args, **kwargs)
    except infomap.InfomapError as error:
        return type(error), str(error)


def _answers(result):
    """Everything a Result reads from its node tables, at every level."""
    answers: dict[Any, Any] = {
        "names": result.names,
        "state_names": result.state_names,
        "labels": result.labels,
        "codelength": result.codelength,
        "num_levels": result.num_levels,
        "num_top_modules": result.num_top_modules,
        "num_leaf_modules": result.num_leaf_modules,
        "provenance": result.provenance(),
    }
    # Past both ends of the tree: the levels the engine folds into the bottom.
    levels = range(-2, result.num_levels + 2)
    for level in levels:
        answers["effective", level] = result.effective_num_modules(level)
    for states in (False, True):
        multilevel = _or_error(result.multilevel_modules, states=states)
        answers["multilevel", states] = multilevel
        if isinstance(multilevel, dict):
            answers["multilevel order", states] = list(multilevel)
        for level in levels:
            answers["modules", level, states] = _or_error(
                result.modules, level, states=states
            )
            answers["nodes", level, states] = list(result.nodes(level, states=states))
    return answers


def _run_again(engine):
    """Re-run ``engine`` into another partition: every node on its own."""
    rerun = engine.run(seed=2, no_infomap=True)
    assert rerun.num_levels == 1
    return rerun


def test_the_cases_cover_deep_and_uneven_trees(tmp_path):
    ragged = _CASES["ragged-tree"].run(_chain(), tmp_path)
    assert ragged.num_levels == 3
    assert {node.depth for node in ragged.nodes()} == {2, 3}

    states = _CASES["ragged-state-tree"]
    ragged_states = states.run(states.engine(), tmp_path)
    assert ragged_states.have_memory
    assert {node.depth for node in ragged_states.nodes(states=True)} == {2, 3}
    assert len(list(ragged_states.nodes(states=True))) == 6
    assert len(list(ragged_states.nodes())) == 5

    assert infomap.run(datasets.nine_triangles(), seed=1).num_levels == 3
    assert infomap.run(datasets.multilayer(), seed=1).have_memory


@_cases
def test_reads_match_the_engine_at_every_level(case, tmp_path):
    engine = case.engine()
    result = case.run(engine, tmp_path)

    for states in (False, True):
        for level in range(-2, result.num_levels + 2):
            # Bound to a name: the columns are views into the C++ table.
            table = engine._core.get_node_data(level, states)
            expected = list(
                zip(table.node_id, table.state_id, table.module_id, strict=True)
            )
            nodes = result.nodes(level, states=states)
            assert [
                (node.node_id, node.state_id, node.module_id) for node in nodes
            ] == expected


@_cases
def test_result_answers_the_same_after_its_engine_ran_again(case, tmp_path):
    expected = _answers(case.run(case.engine(), tmp_path))

    engine = case.engine()
    result = case.run(engine, tmp_path)
    _run_again(engine)

    with pytest.raises(StaleResultError, match="stale Result"):
        list(result.tree())
    assert _answers(result) == expected


@_cases
def test_result_read_before_the_rerun_answers_the_same_after(case, tmp_path):
    engine = case.engine()
    result = case.run(engine, tmp_path)
    expected = _answers(result)

    _run_again(engine)

    assert _answers(result) == expected


@_cases
def test_pickled_result_answers_the_same(case, tmp_path):
    result = case.run(case.engine(), tmp_path)

    restored = pickle.loads(pickle.dumps(result))

    assert restored is not result
    assert _answers(restored) == _answers(result)
    assert repr(restored) == repr(result)
    assert restored.summary() == result.summary()


@_cases
def test_dataframe_is_the_same_after_a_rerun_and_a_pickle(case, tmp_path):
    pytest.importorskip("pandas")
    columns = [
        "node_id",
        "state_id",
        "module_id",
        "flow",
        "depth",
        "layer_id",
        "child_index",
        "modular_centrality",
        "path",
        "name",
        "state_name",
        "label",
    ]

    def frames(result):
        return {
            (level, states): result.to_dataframe(
                columns, level=level, states=states
            ).to_dict("list")
            for level in (1, 2, -1)
            for states in (False, True)
        }

    engine = case.engine()
    result = case.run(engine, tmp_path)
    restored = pickle.loads(pickle.dumps(result))
    expected = frames(case.run(case.engine(), tmp_path))
    _run_again(engine)

    assert frames(result) == expected
    assert frames(restored) == expected


def test_sweep_over_one_network_keeps_every_partition():
    times = [0.2, 1.0, 5.0]

    net = datasets.nine_triangles()
    results = [infomap.run(net, markov_time=time, seed=1) for time in times]

    assert len({result.num_top_modules for result in results}) > 1
    for time, result in zip(times, results, strict=True):
        alone = infomap.run(datasets.nine_triangles(), markov_time=time, seed=1)
        assert result.modules() == alone.modules()
        assert result.multilevel_modules() == alone.multilevel_modules()
        assert result.effective_num_top_modules == alone.effective_num_top_modules
        assert len(set(result.modules().values())) == result.num_top_modules


def test_nodes_acquired_before_a_rerun_are_those_of_their_own_run():
    net = datasets.nine_triangles()
    result = infomap.run(net, seed=1)
    pending = result.nodes()

    rerun = _run_again(net)

    modules = {node.node_id: node.module_id for node in pending}
    assert modules == result.modules()
    assert modules != rerun.modules()


class _CountedTables:
    """Count the node tables an engine hands out."""

    def __init__(self, engine):
        self._core_type = type(engine._core)
        self._original = self._core_type.get_node_data
        self.count = 0

    def __enter__(self):
        original = self._original

        def counting(core, level=1, states=False):
            self.count += 1
            return original(core, level, states)

        self._core_type.get_node_data = counting
        return self

    def __exit__(self, *exc_info):
        self._core_type.get_node_data = self._original


def test_rerun_copies_nothing_for_a_result_nobody_holds():
    engine = _chain()
    engine.run(seed=1)  # dropped at once

    with _CountedTables(engine) as tables:
        held = engine.run(seed=2)
    assert tables.count == 0

    with _CountedTables(engine) as tables:
        engine.run(seed=3)
    # One table: a two-level tree has a single level, and one kind of node.
    assert held.num_levels == 2
    assert tables.count == 1
    # Kept as the engine returned it; nothing is decoded until it is read.
    assert held._snapshots == {}
    with _CountedTables(engine) as tables:
        assert len(held.modules()) == 9
    assert tables.count == 0


def _fail_after_the_tree_is_reset(engine):
    # The cluster file is read late, once the engine has reset its tree.
    with pytest.raises(NetworkParseError):
        engine.run(seed=2, cluster_data="no-such-file.clu")


def _fail_before_the_tree_is_touched(engine):
    with pytest.raises(infomap.InfomapError, match="Unrecognized option"):
        engine.run(seed=2, args="--no-such-flag")


_failures = pytest.mark.parametrize(
    "fail", [_fail_after_the_tree_is_reset, _fail_before_the_tree_is_touched]
)
_engines = pytest.mark.parametrize(
    "make_engine", [datasets.nine_triangles, _stateful_engine]
)


def test_a_failed_run_can_leave_the_engine_with_another_tree():
    # What the guard below is for: the engine's tree after this failure is not
    # the one the first run built.
    engine = datasets.nine_triangles()
    first = engine.run(seed=1)
    assert first.num_levels == 3

    _fail_after_the_tree_is_reset(engine)

    assert engine._core.maxTreeDepth() == 1


@_failures
@_engines
def test_failed_rerun_takes_the_previous_result_off_the_engine(make_engine, fail):
    expected = _answers(make_engine().run(seed=1))
    engine = make_engine()
    result = engine.run(seed=1)

    fail(engine)

    # Python cannot tell whether the failed run got as far as resetting the
    # tree, so the Result stops walking the engine either way ...
    walks = [
        lambda: list(result.tree()),
        lambda: list(result.leaf_modules()),
        lambda: list(result.links()),
        lambda: result.write_tree("unwritten.tree"),
    ]
    for walk in walks:
        with pytest.raises(StaleResultError, match="A re-run that failed counts"):
            walk()
    assert result._repr_html_() is None
    # ... and answers from the node tables it kept before the run started.
    assert _answers(result) == expected


@_engines
def test_run_refused_before_it_starts_leaves_the_previous_result_live(make_engine):
    engine = make_engine()
    result = engine.run(seed=1)
    tree_size = len(list(result.tree()))

    # Refused by the option check, before the engine is asked to run.
    with pytest.raises(ValueError, match="markov_time"):
        engine.run(seed=2, markov_time=-1.0)

    assert len(list(result.tree())) == tree_size


@_engines
def test_a_run_after_a_failed_one_gets_a_live_result(make_engine):
    engine = make_engine()
    first = engine.run(seed=1)
    _fail_after_the_tree_is_reset(engine)

    second = engine.run(seed=1)

    assert len(list(second.tree())) > 0
    assert second.modules() == first.modules()
    with pytest.raises(StaleResultError):
        list(first.tree())


@_failures
def test_infomap_card_survives_a_failed_run(fail):
    im = _stateful_engine()
    result = im.run(seed=1)
    assert "Top-module flow" in im._repr_html_()

    fail(im)

    # Still the instance's latest Result, which its summary describes. The flow
    # strip walks the live tree, so the card goes without it.
    assert im._result is result
    assert im.summary()["codelength"] == result.codelength
    assert f"codelength={result.codelength!r}" in repr(im)
    html = im._repr_html_()
    assert "Codelength" in html
    assert "Top-module flow" not in html

    im.run(seed=1)
    assert "Top-module flow" in im._repr_html_()


def _restored(result):
    return pickle.loads(pickle.dumps(result))


def test_result_pickles_under_every_protocol():
    result = infomap.run(datasets.nine_triangles(), seed=1)

    for protocol in range(pickle.HIGHEST_PROTOCOL + 1):
        restored = pickle.loads(pickle.dumps(result, protocol=protocol))
        assert restored.modules(-1) == result.modules(-1)
        assert restored.codelength == result.codelength


def test_pickle_is_compact():
    # The node tables travel as arrays, not as one Python object per value.
    net = Network()
    net.add_links([(node, node + 1) for node in range(20_000)])
    result = infomap.run(net, seed=1, no_infomap=True)

    assert len(pickle.dumps(result)) < 60 * result.num_nodes


def test_pickled_result_has_no_engine_to_walk(tmp_path):
    pytest.importorskip("networkx")
    result = infomap.run(datasets.two_triangles(), seed=1)
    restored = _restored(result)

    walks = [
        lambda: list(restored.tree()),
        lambda: list(restored.leaf_modules()),
        lambda: list(restored.links()),
        lambda: restored.write_tree(tmp_path / "restored.tree"),
        lambda: restored.to_networkx(),
        lambda: infomap.to_networkx(restored),
    ]
    for walk in walks:
        with pytest.raises(StaleResultError, match="Result without an engine"):
            walk()
    assert not (tmp_path / "restored.tree").exists()
    assert restored._repr_html_() is None

    # The Result it was made from is untouched.
    assert len(list(result.tree())) == 9
    assert len(list(result.links())) == 7


def test_pickled_result_keeps_the_graph_labels():
    nx = pytest.importorskip("networkx")
    graph = nx.Graph([(("a", 1), ("a", 2)), (("a", 2), ("a", 3)), (("a", 3), ("a", 1))])
    result = infomap.run(graph, seed=1)

    restored = _restored(result)

    assert restored.labels == result.labels
    assert set(restored.modules(labels=True)) == set(graph.nodes)
    assert restored.multilevel_modules(labels=True) == result.multilevel_modules(
        labels=True
    )


def test_stale_and_restored_results_pickle_too():
    net = datasets.nine_triangles()
    result = infomap.run(net, seed=1)
    expected = _answers(result)
    _run_again(net)

    twice = _restored(_restored(result))

    assert _answers(twice) == expected


@pytest.mark.parametrize("duplicate", [copy.copy, copy.deepcopy])
def test_copied_result_is_a_snapshot_without_the_engine(duplicate):
    net = datasets.nine_triangles()
    result = infomap.run(net, seed=1)

    copied = duplicate(result)

    assert copied is not result
    assert _answers(copied) == _answers(result)
    with pytest.raises(StaleResultError, match="Result without an engine"):
        list(copied.tree())
    # Copying does not take the engine from the original.
    assert len(list(result.tree())) > 0


def test_result_crosses_a_process_boundary():
    # What a worker process does: run, and send the Result back as a pickle.
    code = (
        "import pickle, sys, infomap;"
        "result = infomap.run(infomap.datasets.nine_triangles(), seed=1);"
        "sys.stdout.buffer.write(pickle.dumps(result))"
    )
    sent = subprocess.run([sys.executable, "-c", code], capture_output=True, check=True)

    received = pickle.loads(sent.stdout)

    here = infomap.run(datasets.nine_triangles(), seed=1)
    assert received.modules() == here.modules()
    assert received.multilevel_modules() == here.multilevel_modules()
    assert received.codelength == here.codelength
    assert received.effective_num_top_modules == here.effective_num_top_modules


def test_legacy_instance_accessors_follow_the_latest_run():
    im = _stateful_engine()
    first = im.run(seed=1)
    first_modules = first.modules()

    second = _run_again(im)

    assert im.get_modules() == second.modules()
    assert first.modules() == first_modules
    assert first.modules() != second.modules()
