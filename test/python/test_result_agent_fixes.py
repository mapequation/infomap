"""Agent-usability fixes on the Result / Network surface.

Covers the improvements that keep an agent from stumbling on the immutable
Result API: a physical-node count off the Result, actionable messages for the
higher-order and stale-Result guards, the ``depth`` spelling on ``write_clu``
(matching the readers), a helpful hint for the ``physical_nodes`` legacy
accessor, and host-aware ``write()`` messages that never advertise a format the
Result cannot write.
"""

from __future__ import annotations

import pytest
from infomap import Infomap, InfomapError, Network, StaleResultError, datasets, run

pytestmark = pytest.mark.fast

_LINKS = [(1, 2), (2, 3), (1, 3), (3, 4), (4, 5), (5, 6), (4, 6)]


def test_num_physical_nodes_first_order_equals_num_nodes():
    result = run(datasets.two_triangles())
    assert result.num_physical_nodes == result.num_nodes == 6


def test_num_physical_nodes_higher_order_counts_physical_nodes():
    result = run(datasets.states())
    assert result.have_memory
    assert result.num_nodes == 6  # state nodes
    assert result.num_physical_nodes == 5  # distinct physical nodes


def test_num_physical_nodes_is_eager_and_survives_rerun():
    im = Infomap()
    im.add_links(_LINKS)
    result = im.run()
    im.run()  # bumps the generation; the Result no longer reads the engine
    assert result.num_physical_nodes == 6  # eager scalar, still valid


def test_physical_nodes_gives_a_result_pointer():
    result = run(datasets.two_triangles())
    with pytest.raises(AttributeError, match=r"result\.nodes\(states=False\)"):
        result.physical_nodes


def test_higher_order_modules_message_points_at_states_true():
    result = run(datasets.states())
    with pytest.raises(InfomapError, match=r"states=True"):
        result.modules(states=False)


def test_stale_result_message_carries_a_remedy():
    im = Infomap()
    im.add_links(_LINKS)
    stale = im.run()
    im.run()
    with pytest.raises(StaleResultError) as excinfo:
        list(stale.tree())
    message = str(excinfo.value)
    assert "stale Result" in message  # original prefix preserved
    assert "before the re-run" in message
    # This used to also require the message to name infomap.run() as the
    # staleness-free alternative. It is not one: run(network) re-runs that same
    # network in place and bumps the generation, so following the advice
    # reproduces this error. The remedy has to be one that actually works.
    assert "infomap.run()" not in message
    assert "its own engine" in message


def test_write_clu_level_aliases_match_and_announce_themselves(tmp_path):
    from infomap._options import LEGACY_SURFACE_WARNING

    result = run(datasets.nine_triangles(), num_trials=2, seed=123)
    by_level = tmp_path / "level.clu"
    by_depth = tmp_path / "depth.clu"
    by_legacy = tmp_path / "legacy.clu"
    positional = tmp_path / "positional.clu"
    result.write_clu(by_level, level=2)
    result.write_clu(positional, False, 2)  # the level stays the third positional
    with pytest.warns(LEGACY_SURFACE_WARNING, match="'depth' is deprecated"):
        result.write_clu(by_depth, depth=2)
    with pytest.warns(LEGACY_SURFACE_WARNING, match="'depth_level' is deprecated"):
        result.write_clu(by_legacy, depth_level=2)
    assert by_level.read_bytes() == by_depth.read_bytes()
    assert by_level.read_bytes() == by_legacy.read_bytes()
    assert by_level.read_bytes() == positional.read_bytes()


def test_infomap_write_clu_alias_warning_names_no_receiver(tmp_path):
    # The same writer mixin serves the stateful Infomap, so the message must
    # not claim the caller used Result.
    from infomap import Infomap
    from infomap._options import LEGACY_SURFACE_WARNING

    im = Infomap(num_trials=1, seed=1)
    im.add_links([(0, 1), (1, 2), (2, 0)])
    im.run()
    with pytest.warns(LEGACY_SURFACE_WARNING) as records:
        im.write_clu(tmp_path / "im.clu", depth=1)
    messages = [str(r.message) for r in records if "'depth'" in str(r.message)]
    assert messages and "on write_clu()" in messages[0]
    assert "Result." not in messages[0]


def test_write_clu_conflicting_level_spellings_raise(tmp_path):
    # Two spellings with different values used to be resolved silently (depth
    # won); picking one would hide a migration mistake, so it is an error, as
    # on to_dataframe.
    result = run(datasets.nine_triangles(), num_trials=2, seed=123)
    with pytest.raises(ValueError, match="Conflicting values for the tree level"):
        result.write_clu(tmp_path / "both.clu", level=2, depth_level=1)


def test_result_write_no_extension_message_excludes_net(tmp_path):
    result = run(datasets.two_triangles())
    with pytest.raises(ValueError) as excinfo:
        result.write(tmp_path / "no_extension")
    message = str(excinfo.value)
    assert ".clu" in message and ".tree" in message
    assert ".net" not in message  # Result cannot write the network serialization


def test_result_write_net_points_to_the_network(tmp_path):
    result = run(datasets.two_triangles())
    with pytest.raises(NotImplementedError, match="network.write_pajek"):
        result.write(tmp_path / "x.net")


def test_modules_names_keys_a_string_labelled_graph_by_label():
    nx = pytest.importorskip("networkx")
    g = nx.Graph([("a", "b"), ("b", "c"), ("c", "a"), ("c", "d")])
    result = run(g)
    assert set(result.modules()) == {0, 1, 2, 3}  # internal ids
    assert set(result.modules(names=True)) == {"a", "b", "c", "d"}
    assert result.modules(names=True) == {
        result.names[node_id]: module_id
        for node_id, module_id in result.modules().items()
    }


def test_modules_names_falls_back_to_the_id_for_unnamed_nodes():
    result = run(_LINKS)
    assert result.names == {}
    assert result.modules(names=True) == result.modules()


def test_modules_names_reads_the_names_a_network_file_carries():
    result = run(datasets.two_triangles())
    assert set(result.modules(names=True)) == set("ABCDEF")


def test_modules_names_follows_the_level():
    result = run(datasets.nine_triangles(), seed=1)
    for level in (1, -1):
        by_id = result.modules(level)
        by_name = result.modules(level, names=True)
        assert by_name == {
            result.names.get(node_id, node_id): module_id
            for node_id, module_id in by_id.items()
        }


def test_modules_names_refuses_state_nodes_with_the_alternative():
    result = run(datasets.states())
    with pytest.raises(ValueError, match=r"to_dataframe\(states=True\)"):
        result.modules(states=True, names=True)


# -- the default state table identifies its rows ----------------------------
# A multilayer run has one row per (layer, node) in the state table. With the
# first-order columns alone those rows shared a node_id and nothing told them
# apart, so every reader had to know to ask for state_id and layer_id.


def test_state_table_of_a_multilayer_run_carries_state_and_layer_ids():
    pytest.importorskip("pandas")
    result = run(datasets.multilayer())

    table = result.to_dataframe(states=True)

    assert list(table.columns) == [
        "node_id",
        "module_id",
        "flow",
        "path",
        "name",
        "state_id",
        "layer_id",
    ]
    assert table["state_id"].is_unique
    assert set(table["layer_id"]) == {1, 2}
    # node_id alone does not identify a row; with the layer it does.
    assert not table["node_id"].is_unique
    assert not table.duplicated(["layer_id", "node_id"]).any()


def test_state_table_of_a_memory_run_carries_state_ids_but_no_layer():
    pytest.importorskip("pandas")
    result = run(datasets.states())

    table = result.to_dataframe(states=True)

    assert list(table.columns) == [
        "node_id",
        "module_id",
        "flow",
        "path",
        "name",
        "state_id",
    ]
    assert table["state_id"].is_unique


@pytest.mark.parametrize("states", [False, True])
def test_first_order_default_table_is_unchanged(states):
    pytest.importorskip("pandas")
    result = run(_LINKS)

    table = result.to_dataframe(states=states)

    assert list(table.columns) == ["node_id", "module_id", "flow", "path", "name"]


def test_physical_table_of_a_multilayer_run_is_unchanged():
    pytest.importorskip("pandas")
    result = run(datasets.multilayer())

    table = result.to_dataframe()

    assert list(table.columns) == ["node_id", "module_id", "flow", "path", "name"]


def test_explicit_columns_override_the_state_table_default():
    pytest.importorskip("pandas")
    result = run(datasets.multilayer())

    table = result.to_dataframe(["node_id", "module_id"], states=True)

    assert list(table.columns) == ["node_id", "module_id"]


# -- the result says what the run assumed ------------------------------------
# A link list or a file runs undirected with one trial unless told otherwise.
# Nothing on the result said so: the repr carried the outcome only, and the
# flow model was three keys deep in provenance().


def test_result_reports_the_defaults_a_link_list_ran_with():
    result = run(_LINKS)

    assert result.flow_model == "undirected"
    assert result.num_trials == 1
    assert result.seed == 123
    assert repr(result).endswith("flow_model='undirected', num_trials=1, seed=123)")


def test_result_reports_the_options_it_was_given():
    result = run(_LINKS, directed=True, num_trials=3, seed=7)

    assert result.flow_model == "directed"
    assert result.num_trials == 3
    assert result.num_trials == len(result.codelengths)
    assert result.seed == 7
    assert "flow_model='directed', num_trials=3, seed=7" in repr(result)


def test_result_flow_model_is_the_effective_one_however_it_was_chosen():
    nx = pytest.importorskip("networkx")
    graph = nx.DiGraph([(1, 2), (2, 3), (3, 1)])

    # The adapter reads the direction off the graph's type; the canonical
    # config's own "directed" entry only records the shorthand flag.
    result = run(graph)

    assert result.flow_model == "directed"
    assert result.provenance()["config"]["directed"] is False
    assert run(_LINKS, flow_model="undirdir").flow_model == "undirdir"


def test_result_flow_model_of_intra_layer_multilayer_input_is_directed():
    # The engine expands undirected intra-layer links to both directions and
    # runs the directed model: the undirected multilayer flow. The property
    # reports the model that ran; the request is in the argument string.
    def intra_layer_network():
        return Network().add_multilayer_intra_links(
            [(1, 1, 2), (1, 2, 3), (1, 3, 1), (2, 1, 4), (2, 4, 5), (2, 5, 1)]
        )

    expanded = run(intra_layer_network())
    one_way = run(intra_layer_network(), directed=True)

    assert expanded.flow_model == one_way.flow_model == "directed"
    assert expanded.num_links == 2 * one_way.num_links
    assert "--directed" not in expanded.provenance()["args"]
    assert "--directed" in one_way.provenance()["args"]


def test_modules_names_on_a_higher_order_result_points_at_the_state_table():
    result = run(datasets.multilayer())

    # Not the "pass states=True" message: names=True refuses that too.
    with pytest.raises(ValueError, match=r"to_dataframe\(states=True\)"):
        result.modules(names=True)


def test_result_run_assumptions_survive_a_rerun_of_the_engine():
    network = datasets.two_triangles()
    first = run(network, seed=5, num_trials=2)

    run(network, seed=9, num_trials=4, directed=True)

    assert (first.flow_model, first.num_trials, first.seed) == ("undirected", 2, 5)
    assert "num_trials=2, seed=5" in repr(first)
