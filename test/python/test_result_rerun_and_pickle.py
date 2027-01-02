"""A ``Result`` outlives the run that produced it.

Every run has an engine of its own, which the ``Result`` keeps, and a pickled
``Result`` takes the node tables with it. These tests hold both to the answers
of a run that stands alone, at every level and for both kinds of node, and pin
down what goes: the links of a network that has changed, and the engine of a
pickled ``Result``.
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


def _walks(result):
    """Everything a Result reads from its engine and its network."""
    return {
        "tree": [(node.path, node.flow) for node in result.tree()],
        "state tree": [(node.path, node.state_id) for node in result.tree(states=True)],
        "leaf modules": [node.path for node in result.leaf_modules()],
        "links": list(result.links()),
        "flow links": list(result.links("flow")),
    }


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
    walks = _walks(result)
    _run_again(engine)

    assert _answers(result) == expected
    assert _walks(result) == walks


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


def test_links_of_a_multilayer_network_go_with_its_settings():
    net = datasets.multilayer_intra()
    result = net.run(seed=1, multilayer_relax_rate=0.1)
    links = list(result.links())
    net.run(seed=1, multilayer_relax_rate=0.1)
    assert list(result.links()) == links

    # Another rate gives the network other links between its layers.
    net.run(seed=1, multilayer_relax_rate=0.9)

    with pytest.raises(StaleResultError, match="its network has changed"):
        result.links()
    assert len(list(result.tree(states=True))) > result.num_nodes


def _fail_late(engine):
    # The cluster file is read once the engine has reset its tree.
    with pytest.raises(NetworkParseError):
        engine.run(seed=2, cluster_data="no-such-file.clu")


def _fail_early(engine):
    with pytest.raises(infomap.InfomapError, match="Unrecognized option"):
        engine.run(seed=2, args="--no-such-flag")


_failures = pytest.mark.parametrize("fail", [_fail_late, _fail_early])
_engines = pytest.mark.parametrize(
    "make_engine", [datasets.nine_triangles, _stateful_engine]
)


@_failures
@_engines
def test_failed_rerun_leaves_the_previous_result_alone(make_engine, fail, tmp_path):
    engine = make_engine()
    result = engine.run(seed=1)
    expected = _answers(result), _walks(result)

    fail(engine)

    assert (_answers(result), _walks(result)) == expected
    result.write_tree(tmp_path / "written.tree")
    assert "Top-module flow" in result._repr_html_()


@_engines
def test_a_run_after_a_failed_one_is_as_any_other(make_engine):
    engine = make_engine()
    first = engine.run(seed=1)
    _fail_late(engine)

    second = engine.run(seed=1)

    assert _answers(second) == _answers(first)
    assert _walks(second) == _walks(first)


@_failures
def test_infomap_has_no_result_after_a_failed_run(fail):
    im = _stateful_engine()
    im.run(seed=1)
    assert "Top-module flow" in im._repr_html_()

    fail(im)

    assert im.summary()["status"] == "not run"
    assert "Top-module flow" not in im._repr_html_()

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
