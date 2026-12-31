from __future__ import annotations

import gc
import re
import weakref

import pytest
from infomap import Infomap, NetworkParseError, Result, __version__, datasets, run
from infomap._options import LEGACY_SURFACE_WARNING


def _two_triangles() -> Infomap:
    im = Infomap(silent=True)
    im.add_link(0, 1)
    im.add_link(1, 2)
    im.add_link(2, 0)
    im.add_link(2, 3)
    im.add_link(3, 4)
    im.add_link(4, 5)
    im.add_link(5, 3)
    return im


@pytest.mark.fast
def test_get_node_data_single_traversal_matches_get_modules():
    im = _two_triangles()
    im.run()
    nd = im._core.get_node_data(1, False)
    by_node = dict(zip(list(nd.node_id), list(nd.module_id), strict=True))
    assert by_node == im.get_modules(1, False)


@pytest.mark.fast
def test_finished_engine_is_freed_by_reference_counting():
    # A worker running many short runs grew by a network per run while the
    # engine and its Result referred to each other strongly: only a full
    # cyclic collection freed them (#1465). The Result owns the engine; nothing else
    # may keep it alive.
    gc.disable()
    try:
        im = _two_triangles()
        result = im.run()
        engine = weakref.ref(im)
        del im
        assert engine() is not None, "the Result reads the engine's result tree"
        del result
        assert engine() is None

        result = run([(0, 1), (1, 2), (2, 0), (2, 3)], silent=True)
        engine = weakref.ref(result._engine)
        del result
        assert engine() is None
    finally:
        gc.enable()


@pytest.mark.fast
def test_summary_after_the_result_was_dropped():
    im = _two_triangles()
    codelength = im.run().codelength
    assert im._result.codelength == codelength
    assert im.summary()["codelength"] == codelength


@pytest.mark.fast
def test_run_returns_result_with_eager_scalars():
    im = _two_triangles()
    result = im.run()

    assert isinstance(result, Result)
    assert result is im._result
    assert result.codelength == im.codelength
    assert result.num_top_modules == im.num_top_modules
    assert result.num_levels == im.max_depth
    assert result.num_non_trivial_top_modules == im.num_non_trivial_top_modules
    assert result.index_codelength == im.index_codelength
    assert result.module_codelength == im.module_codelength
    assert result.one_level_codelength == im.one_level_codelength
    assert result.relative_codelength_savings == im.relative_codelength_savings
    assert result.entropy_rate == im.entropy_rate
    assert result.meta_codelength == im.meta_codelength
    assert result.num_nodes == im.num_nodes
    assert result.num_links == im.num_links


@pytest.mark.fast
def test_effective_num_modules_is_computed_lazily(monkeypatch, example_network_path):
    """``effective_num_*`` must not traverse the result tree until read.

    Computing them eagerly in ``Result.__init__`` walked the whole tree (twice)
    on every ``run()``, roughly doubling ``run()`` wall-clock for mid-size
    networks even when the caller never reads them.
    """
    calls: list[int] = []
    im = Infomap(silent=True, seed=1, num_trials=2)
    im.read_file(str(example_network_path("ninetriangles.net")))
    original = im._core.getEffectiveNumModules

    def counting(level):
        calls.append(level)
        return original(level)

    monkeypatch.setattr(im._core, "getEffectiveNumModules", counting, raising=False)

    result = im.run()

    # Nothing computed just by running.
    assert calls == []

    # The top modules have submodules, so the two levels are different ones.
    assert result.num_levels > 2

    # First read computes; depth is the only thing requested.
    _ = result.effective_num_top_modules
    assert calls == [1]
    _ = result.effective_num_leaf_modules
    assert calls == [1, -1]

    # Cached: a second read does not recompute.
    _ = result.effective_num_top_modules
    _ = result.effective_num_leaf_modules
    assert calls == [1, -1]


@pytest.mark.fast
def test_effective_num_modules_cached_value_survives_rerun():
    """Once read, the snapshot value is cached and stays valid after a re-run."""
    im = _two_triangles()
    result = im.run()

    top = result.effective_num_top_modules
    leaf = result.effective_num_leaf_modules

    im.run()  # rebuilds the C++ tree

    assert result.effective_num_top_modules == top
    assert result.effective_num_leaf_modules == leaf


def test_effective_num_modules_matches_modules_on_ragged_tree(
    make_infomap, example_network_path
):
    """Count modules, not leaf nodes, below the top level of a ragged tree.

    A leaf module that ends above ``level`` stands for itself there, as in
    ``modules(level)``, so the value is the perplexity of the module flows that
    ``modules(level)`` gives.
    """
    from collections import defaultdict

    from infomap._results import perplexity

    im = make_infomap(seed=1, num_trials=2)
    im.read_file(str(example_network_path("ninetriangles.net")))
    result = im.run()
    depths = {node.depth for node in result.nodes()}
    assert len(depths) > 1, "the tree must be ragged for this test"

    flow = {node.node_id: node.flow for node in result.nodes()}
    for level in range(1, max(depths) + 2):
        module_flow: dict[int, float] = defaultdict(float)
        for node_id, module in result.modules(level=level).items():
            module_flow[module] += flow[node_id]
        expected = perplexity(module_flow.values())
        assert result.effective_num_modules(level) == pytest.approx(expected)
        with pytest.warns(LEGACY_SURFACE_WARNING):
            legacy = im.get_effective_num_modules(level)
        assert legacy == pytest.approx(expected)


@pytest.mark.fast
def test_result_modules_matches_get_modules():
    im = _two_triangles()
    result = im.run()
    assert result.modules() == im.get_modules()
    assert result.modules(1, states=False) == im.get_modules(1, False)


@pytest.mark.fast
def test_result_is_frozen():
    im = _two_triangles()
    result = im.run()
    with pytest.raises(AttributeError):
        result.codelength = 0.0
    with pytest.raises(AttributeError):
        result._summary = 0.0
    with pytest.raises(AttributeError):
        del result._summary


@pytest.mark.fast
def test_result_nodes_yield_immutable_treenodes():
    im = _two_triangles()
    result = im.run()
    nodes = list(result.nodes())
    assert len(nodes) == 6
    node = nodes[0]
    assert node.node_id in {1, 2, 3, 4, 5, 6}
    assert isinstance(node.path, tuple)
    with pytest.raises(AttributeError):
        node.node_id = 99


@pytest.mark.fast
def test_result_modules_raises_on_higher_order_without_states(network_fixture_path):
    im = Infomap(silent=True)
    im.read_file(str(network_fixture_path("states.net")))
    result = im.run()
    assert result.have_memory
    with pytest.raises(RuntimeError, match="higher-order network without states"):
        result.modules(states=False)
    # states=True is fine and matches the legacy accessor.
    assert result.modules(states=True) == im.get_modules(1, True)


_STATES_NET_STATE_NAMES = {
    1: "α~_i",
    2: "β~_j",
    3: "γ~_k",
    4: "δ~_i",
    5: "ε~_l",
    6: "ζ~_m",
}
_STATES_NET_PHYSICAL_NAMES = {1: "i", 2: "j", 3: "k", 4: "l", 5: "m"}


@pytest.mark.fast
def test_state_names_accessor_exposes_state_node_names(network_fixture_path):
    im = Infomap(silent=True)
    im.read_file(str(network_fixture_path("states.net")))
    result = im.run()

    # New accessor: state_id -> state-node name (parsed from the *States section).
    assert result.state_names == _STATES_NET_STATE_NAMES
    # Physical names stay keyed by node_id, unchanged.
    assert result.names == _STATES_NET_PHYSICAL_NAMES


@pytest.mark.fast
def test_to_dataframe_state_name_column_distinguishes_state_nodes(
    network_fixture_path,
):
    pytest.importorskip("pandas")
    im = Infomap(silent=True)
    im.read_file(str(network_fixture_path("states.net")))
    result = im.run()

    df = result.to_dataframe(
        states=True, columns=["state_id", "node_id", "name", "state_name"]
    )

    # The "state_name" column carries the per-state-node name.
    assert (
        dict(zip(df["state_id"], df["state_name"], strict=True))
        == _STATES_NET_STATE_NAMES
    )
    # The "name" column is unchanged: the physical name keyed by node_id.
    assert all(
        name == _STATES_NET_PHYSICAL_NAMES[node_id]
        for node_id, name in zip(df["node_id"], df["name"], strict=True)
    )
    # State nodes 1 and 4 are both physical node 1: the physical name collapses
    # them to "i", while state_name keeps them distinct.
    node1 = df[df["node_id"] == 1]
    assert sorted(node1["state_name"]) == ["α~_i", "δ~_i"]
    assert list(node1["name"]) == ["i", "i"]

    # nodes() exposes the same state_name on each TreeNode.
    assert {n.state_id: n.state_name for n in result.nodes(states=True)} == (
        _STATES_NET_STATE_NAMES
    )


@pytest.mark.fast
def test_state_name_falls_back_to_physical_name_for_first_order(example_network_path):
    pytest.importorskip("pandas")
    im = Infomap(silent=True)
    im.read_file(str(example_network_path("twotriangles.net")))
    result = im.run()

    # A first-order network has no per-state names.
    assert result.state_names == {}

    df = result.to_dataframe(columns=["node_id", "name", "state_name"])
    # state_name falls back to the physical name.
    assert list(df["state_name"]) == list(df["name"])


@pytest.mark.fast
def test_stale_result_keeps_its_partition_but_stops_walking_the_engine():
    pytest.importorskip("pandas")
    im = _two_triangles()
    first = im.run()
    first_codelength = first.codelength
    first_modules = im.get_modules()

    # Re-run: the C++ tree is rebuilt. The first Result kept its own node
    # tables, so its partition still answers ...
    second = im.run()
    assert second is not first

    assert first.modules() == first_modules
    assert {node.node_id: node.module_id for node in first.nodes()} == first_modules
    assert sorted(first.to_dataframe(columns=["node_id"])["node_id"]) == sorted(
        first_modules
    )

    # ... while a walk over the engine must raise instead of reading the
    # rebuilt tree.
    with pytest.raises(RuntimeError, match="stale Result"):
        list(first.tree())
    with pytest.raises(RuntimeError, match="stale Result"):
        list(first.leaf_modules())

    # Eager scalars captured at run() time stay valid on the stale Result.
    assert first.codelength == first_codelength

    # The current Result still works.
    assert second.modules() == im.get_modules()


@pytest.mark.fast
def test_stale_result_raises_when_iterator_acquired_before_rerun():
    # tree()/leaf_modules() hand back live engine iterators. Acquiring one and
    # *then* re-running must raise on consumption -- the guard fires before each
    # step, not only at call time -- rather than walking a rebuilt C++ tree.
    im = _two_triangles()
    first = im.run()
    tree_it = first.tree()
    leaf_it = first.leaf_modules()

    im.run()  # rebuilds the C++ tree

    with pytest.raises(RuntimeError, match="stale Result"):
        list(tree_it)
    with pytest.raises(RuntimeError, match="stale Result"):
        list(leaf_it)


@pytest.mark.fast
def test_result_node_data_is_cached_per_level_states():
    im = _two_triangles()
    result = im.run()

    call_count = 0
    original = type(im._core).get_node_data

    def counting_get_node_data(self, level=1, states=False):
        nonlocal call_count
        call_count += 1
        return original(self, level, states)

    type(im._core).get_node_data = counting_get_node_data
    try:
        result.modules()
        result.modules()
        list(result.nodes())
        assert call_count == 1  # one (level=1, states=False) traversal, cached
    finally:
        type(im._core).get_node_data = original


@pytest.mark.fast
def test_stale_result_raises_on_links_acquired_before_rerun():
    im = _two_triangles()
    first = im.run()
    links = first.links(data="flow")  # acquire before rerun
    im.run()
    with pytest.raises(RuntimeError, match="stale Result"):
        list(links)


@pytest.mark.fast
def test_directed_is_an_eager_snapshot_and_export_guards():
    pytest.importorskip("networkx")
    import infomap

    im = _two_triangles()
    first = im.run()
    assert isinstance(first._summary["directed"], bool)  # captured eagerly in __init__
    assert infomap.to_networkx(first).number_of_nodes() > 0
    im.run()  # rerun -> export of the stale Result must raise, not read the engine
    with pytest.raises(RuntimeError, match="stale Result"):
        infomap.to_networkx(first)


@pytest.mark.fast
def test_treenode_is_immutable_to_delete():
    node = next(_two_triangles().run().nodes())
    with pytest.raises(AttributeError):
        del node.node_id


def test_to_dataframe_depth_and_deprecated_aliases_agree(
    make_infomap, example_network_path
):
    pytest.importorskip("pandas")

    im = make_infomap(num_trials=10)
    im.read_file(str(example_network_path("ninetriangles.net")))
    result = im.run()

    by_level = result.to_dataframe(columns=["node_id", "module_id"], level=2)
    with pytest.warns(LEGACY_SURFACE_WARNING, match="'depth' is deprecated"):
        by_depth = result.to_dataframe(columns=["node_id", "module_id"], depth=2)
    with pytest.warns(LEGACY_SURFACE_WARNING, match="'depth_level' is deprecated"):
        by_depth_level = result.to_dataframe(
            columns=["node_id", "module_id"], depth_level=2
        )

    assert by_level.equals(by_depth)
    assert by_level.equals(by_depth_level)

    # Equal values across the primary kwarg and an alias are accepted.
    with pytest.warns(LEGACY_SURFACE_WARNING):
        both = result.to_dataframe(columns=["node_id"], level=2, depth_level=2)
    assert both.equals(result.to_dataframe(columns=["node_id"], level=2))


def test_to_dataframe_conflicting_depth_aliases_raise(
    make_infomap, example_network_path
):
    pytest.importorskip("pandas")

    im = make_infomap(num_trials=10)
    im.read_file(str(example_network_path("ninetriangles.net")))
    result = im.run()

    with pytest.raises(ValueError, match="Conflicting values for the tree level"):
        result.to_dataframe(depth=1, level=2)


def test_to_dataframe_resolves_the_selector_before_needing_pandas(
    monkeypatch, make_infomap, example_network_path
):
    # Without pandas, a conflicting pair of spellings is still the documented
    # ValueError, and a deprecated spelling is still announced -- the selector
    # is resolved before the pandas guard, as on every other reader.
    import infomap.result as result_module

    def no_pandas(_what):
        raise ImportError("pandas is not installed")

    monkeypatch.setattr(result_module, "require_pandas", no_pandas)
    im = make_infomap(num_trials=1, seed=1)
    im.read_file(str(example_network_path("ninetriangles.net")))
    result = im.run()
    with pytest.raises(ValueError, match="Conflicting values for the tree level"):
        result.to_dataframe(level=1, depth=2)
    with (
        pytest.warns(LEGACY_SURFACE_WARNING, match="'depth' is deprecated"),
        pytest.raises(ImportError),
    ):
        result.to_dataframe(depth=2)


def test_legacy_max_depth_points_at_num_levels():
    # The legacy Infomap.max_depth used to steer to result.max_depth, itself a
    # deprecated alias now; the replacement is the canonical property.
    from infomap._results import _LEGACY_RESULT_ACCESSORS

    assert _LEGACY_RESULT_ACCESSORS["max_depth"] == "result.num_levels"


def test_nodes_iterator_acquired_before_a_rerun_yields_its_own_run(
    make_infomap,
    example_network_path,
):
    # The selector is resolved when nodes() is called, but the snapshot is
    # taken when the first node is pulled. An iterator that outlived a re-run
    # reads the node tables its Result kept, not the rebuilt tree.
    im = make_infomap(num_trials=1, seed=1)
    im.read_file(str(example_network_path("ninetriangles.net")))
    result = im.run()
    expected = im.get_modules()
    pending = result.nodes(level=1)
    rerun = im.run(no_infomap=True)
    assert rerun.modules() != expected
    assert {node.node_id: node.module_id for node in pending} == expected


def test_modules_conflicting_spellings_raise_before_the_higher_order_guard(
    network_fixture_path,
):
    # On a higher-order result, modules() without states= raises InfomapError;
    # a conflicting selector pair must still be the documented ValueError, so
    # the selector is resolved first.
    from infomap import Infomap

    im = Infomap(num_trials=1, seed=1)
    im.read_file(str(network_fixture_path("states.net")))
    result = im.run()
    with pytest.raises(ValueError, match="Conflicting values for the tree level"):
        result.modules(level=2, depth=1)


def test_to_dataframe_index_true_is_rejected(make_infomap, example_network_path):
    pytest.importorskip("pandas")

    im = make_infomap(num_trials=10)
    im.read_file(str(example_network_path("ninetriangles.net")))
    result = im.run()

    # index=True has no column to key on; it must raise clearly instead of a
    # bare pandas KeyError(True).
    with pytest.raises(TypeError, match="index=True is not a column"):
        result.to_dataframe(index=True)

    # A real column key still works, and False/None keep the RangeIndex.
    assert result.to_dataframe(index="node_id").index.name == "node_id"
    assert result.to_dataframe(index=False).index.name is None


def test_level_is_the_canonical_selector_and_the_aliases_announce_themselves(
    make_infomap, example_network_path
):
    """#789: `level` selects the tree level everywhere and is silent; `depth`
    and `depth_level` keep working, announce themselves on the legacy tier
    (they leave in 3.0), and name the caller's line."""
    pytest.importorskip("pandas")
    import warnings

    im = make_infomap(num_trials=10)
    im.read_file(str(example_network_path("ninetriangles.net")))
    result = im.run()

    with warnings.catch_warnings():
        warnings.simplefilter("error", DeprecationWarning)
        warnings.simplefilter("error", FutureWarning)
        expected_modules = result.modules(level=2)
        expected_nodes = [n.node_id for n in result.nodes(level=2)]
        expected_tree = sum(1 for _ in result.tree(level=2))
        expected_effective = result.effective_num_modules(level=2)
        result.to_dataframe(level=2)
        # Positional stays the level, as before.
        assert result.modules(2) == expected_modules

    for call in (
        lambda: result.modules(depth=2),
        lambda: [n.node_id for n in result.nodes(depth=2)],
        lambda: sum(1 for _ in result.tree(depth=2)),
        lambda: result.effective_num_modules(depth=2),
    ):
        with warnings.catch_warnings(record=True) as records:
            warnings.simplefilter("always")
            call()
        legacy = [r for r in records if issubclass(r.category, LEGACY_SURFACE_WARNING)]
        assert len(legacy) == 1, [str(r.message) for r in records]
        assert "'depth' is deprecated as the level selector" in str(legacy[0].message)
        assert "level=2" in str(legacy[0].message)
        assert legacy[0].filename == __file__
    assert result.modules(depth=2) == expected_modules
    assert [n.node_id for n in result.nodes(depth=2)] == expected_nodes
    assert sum(1 for _ in result.tree(depth=2)) == expected_tree
    assert result.effective_num_modules(depth=2) == expected_effective

    # A node's own depth is a different quantity and keeps its name: the leaves
    # of the level-2 view sit below the two module levels above them.
    assert all(n.depth >= 2 for n in result.nodes(level=2))

    # nodes() announces the alias when called, not when the first node is
    # pulled, so an unconsumed iterator still tells the caller.
    with warnings.catch_warnings(record=True) as records:
        warnings.simplefilter("always")
        unconsumed = result.nodes(depth=2)
    assert any(issubclass(r.category, LEGACY_SURFACE_WARNING) for r in records)
    del unconsumed

    # The pre-redesign spelling is an alias on every reader, not only on
    # to_dataframe and write_clu.
    with pytest.warns(LEGACY_SURFACE_WARNING, match="'depth_level' is deprecated"):
        assert result.modules(depth_level=2) == expected_modules
    with pytest.warns(LEGACY_SURFACE_WARNING, match="'depth_level'"):
        assert [n.node_id for n in result.nodes(depth_level=2)] == expected_nodes
    with pytest.warns(LEGACY_SURFACE_WARNING, match="'depth_level'"):
        assert sum(1 for _ in result.tree(depth_level=2)) == expected_tree
    with pytest.warns(LEGACY_SURFACE_WARNING, match="'depth_level'"):
        assert result.effective_num_modules(depth_level=2) == expected_effective

    # max_depth follows the same word: deprecated alias of num_levels.
    with warnings.catch_warnings(record=True) as records:
        warnings.simplefilter("always")
        assert result.max_depth == result.num_levels
    legacy = [r for r in records if issubclass(r.category, LEGACY_SURFACE_WARNING)]
    assert len(legacy) == 1 and "num_levels" in str(legacy[0].message)
    assert legacy[0].filename == __file__


@pytest.mark.fast
def test_result_repr_is_concise_text():
    text = repr(_two_triangles().run())
    assert text.startswith("Result(")
    assert "codelength" in text


@pytest.mark.fast
def test_infomap_backed_result_renders_html_card():
    html = _two_triangles().run()._repr_html_()
    assert isinstance(html, str) and "infomap" in html.lower()


@pytest.mark.fast
def test_network_backed_result_html_declines_without_crashing():
    # datasets return a Network, so this Result is Network-backed; the rich card
    # is engine-specific, so _repr_html_ declines (None) and the notebook falls
    # back to the text repr instead of raising 'Network has no attribute summary'.
    result = run(datasets.two_triangles(), seed=1)
    assert result._repr_html_() is None
    assert repr(result).startswith("Result(")


@pytest.mark.fast
def test_stale_result_html_declines():
    im = _two_triangles()
    first = im.run()
    im.run()  # re-run makes `first` stale
    assert first._repr_html_() is None


def test_result_provenance_records_seed_config_and_input(example_network_path):
    # #1026: a program could not log what it ran without a manifest-file round
    # trip. The record is the engine's own, so it matches the headers.
    path = example_network_path("twotriangles.net")
    result = run(str(path), seed=7, num_trials=2)
    record = result.provenance()

    assert record["version"] == f"v{__version__}"
    assert record["seed"] == 7
    assert record["trials"] == 2 and record["numTrials"] == 2
    assert record["config"]["seed"] == 7
    assert len(record["configFingerprint"]) == 16
    assert record["input"]["path"] == str(path)
    assert record["input"]["size"] == path.stat().st_size
    assert len(record["input"]["hash"]) == 16
    assert record["clusterData"] is None and record["metaData"] is None
    # A copy: mutating it does not touch the Result.
    record["seed"] = 0
    assert result.provenance()["seed"] == 7

    # In memory: no input identity, but the configuration and seed are there.
    in_memory = run([(0, 1), (1, 2), (2, 0)], seed=7)
    assert in_memory.provenance()["input"] is None
    assert in_memory.provenance()["seed"] == 7


def test_infomap_keeps_the_options_it_was_built_with():
    from infomap import Options

    im = Infomap(seed=7, options=Options(num_trials=3, regularized=True))
    assert im.options.seed == 7
    assert im.options.num_trials == 3
    assert im.options.regularized is True
    assert isinstance(im.options, Options)


def test_provenance_input_identity_follows_what_was_actually_read(
    tmp_path, example_network_path
):
    """Only a network that came from one file gets an input identity.

    The path is recorded after a successful read, so a failed one leaves no
    claim, and a union accumulated from several files has no single identity to
    report rather than the last file's.
    """
    first = example_network_path("twotriangles.net")
    second = example_network_path("ninetriangles.net")

    im = Infomap(num_trials=1, seed=1)
    im.read_file(str(first))
    assert im.run().provenance()["input"]["path"] == str(first)

    # A second accumulated file makes the network a union of both.
    union = Infomap(num_trials=1, seed=1)
    union.read_file(str(first))
    union.read_file(str(second))
    assert union.run().provenance()["input"] is None

    # accumulate=False replaces the network, so the new file is the sole source.
    replaced = Infomap(num_trials=1, seed=1)
    replaced.read_file(str(first))
    replaced.read_file(str(second), accumulate=False)
    assert replaced.run().provenance()["input"]["path"] == str(second)

    # A read that failed never becomes the identity of what did get read, and
    # it leaves the network unidentifiable: the parser writes straight into it,
    # so a malformed file can leave part of itself behind and nothing says how
    # far it got. Replacing the network is what restores an identity.
    after_failure = Infomap(num_trials=1, seed=1)
    with pytest.raises(NetworkParseError):
        after_failure.read_file(str(tmp_path / "missing.net"))
    after_failure.read_file(str(first))
    assert after_failure.run().provenance()["input"] is None

    recovered = Infomap(num_trials=1, seed=1)
    with pytest.raises(NetworkParseError):
        recovered.read_file(str(tmp_path / "missing.net"))
    recovered.read_file(str(first), accumulate=False)
    assert recovered.run().provenance()["input"]["path"] == str(first)

    # The case the rule exists for: a partial parse over a network read from a
    # file. Node and link counts cannot detect it, because the malformed file's
    # ids overlap what is already there.
    partial = tmp_path / "partial.net"
    partial.write_text('*Vertices 3\n1 "a"\n2 "b"\n3 "c"\n*Edges\n1 2\nnot-an-id 3\n')

    for accumulate in (True, False):
        broken = Infomap(num_trials=1, seed=1)
        broken.read_file(str(first))
        with pytest.raises(NetworkParseError):
            broken.read_file(str(partial), accumulate=accumulate)
        assert broken.run().provenance()["input"] is None

    # Building on top of a file makes the network a mixture the file alone does
    # not describe, so it stops identifying the run -- in either order, since
    # a read with the default accumulate=True keeps what was there.
    extended = Infomap(num_trials=1, seed=1)
    extended.read_file(str(first))
    extended.add_link(90, 91)
    assert extended.run().provenance()["input"] is None

    built_first = Infomap(num_trials=1, seed=1)
    built_first.add_link(90, 91)
    built_first.read_file(str(first))
    assert built_first.run().provenance()["input"] is None

    # accumulate=False replaces the network, so the in-memory content is gone
    # and the file is the sole source again.
    built_then_replaced = Infomap(num_trials=1, seed=1)
    built_then_replaced.add_link(90, 91)
    built_then_replaced.read_file(str(first), accumulate=False)
    assert built_then_replaced.run().provenance()["input"]["path"] == str(first)

    # The mutators Python reaches through the network proxy invalidate too.
    removed = Infomap(num_trials=1, seed=1)
    removed.read_file(str(first))
    removed.remove_link(1, 2)
    assert removed.run().provenance()["input"] is None

    with_meta = Infomap(num_trials=1, seed=1)
    with_meta.read_file(str(first))
    with_meta.set_meta_data(1, 7)
    assert with_meta.run().provenance()["input"] is None


def test_provenance_hashes_the_content_that_was_read(tmp_path):
    """The identity is captured at the read, not at the run.

    A file edited in between would otherwise be hashed in the name of a
    partition computed from the content that was actually parsed.
    """
    path = tmp_path / "net.net"
    path.write_text("*Edges\n1 2 1.0\n2 3 1.0\n3 1 1.0\n", encoding="utf-8")

    im = Infomap(num_trials=1, seed=1)
    im.read_file(str(path))
    at_read = run(str(path), seed=1).provenance()["input"]["hash"]

    # Same length, different content: the run must report what it parsed.
    path.write_text("*Edges\n1 2 9.0\n2 3 1.0\n3 1 1.0\n", encoding="utf-8")
    assert im.run().provenance()["input"]["hash"] == at_read
    assert run(str(path), seed=1).provenance()["input"]["hash"] != at_read


@pytest.mark.parametrize("data", ["weight", "flow"])
@pytest.mark.parametrize(
    "dataset", ["two_triangles", "states", "multilayer", "bipartite"]
)
def test_links_come_ordered_by_id_with_the_engine_values(tmp_path, dataset, data):
    # A multilayer network without inter links stores its relax links compactly,
    # not in id order.
    im = getattr(datasets, dataset)()
    result = im.run(seed=1)

    # The engine writes the same links to its network files.
    path = tmp_path / "links.net"
    if data == "flow":
        im.write_pajek(path, flow=True)
    else:
        im.write_state_network(path)
    section = re.split(r"\*(?:Links|Edges|Arcs)\n", path.read_text())[1]
    rows = [row.split() for row in section.splitlines() if row[0] != "#"]
    expected = {(int(row[0]), int(row[1])): float(row[2]) for row in rows}

    links = list(result.links(data=data))
    assert [link[:2] for link in links] == sorted(expected)
    values = [link[2] for link in links]
    assert values == pytest.approx([expected[link[:2]] for link in links], rel=1e-5)
