"""Agent-usability guards on ``infomap.run`` / ``Network.run`` / ``Options``.

These pin the fixes that turn silent-wrong or unguided-error footguns into
actionable messages: a dense adjacency matrix is rejected instead of silently
misread as link rows; input-adapter kwargs on a link iterable point at
``Network.from_*``; ``initial_partition`` on a graph accepts the graph's own
labels (matching ``find_communities``); ``Network.run`` takes the five
common-tier keywords like its sibling run APIs; ``Options`` rejects an unknown
keyword with a "did you mean" suggestion; a single ``output`` format string is
rejected with a list hint instead of a per-character error; an unknown
``flow_model`` names the valid choices; and inert removed console options warn
instead of no-op.
"""

from __future__ import annotations

import warnings

import networkx as nx
import pytest
from infomap import Infomap, Network, Options, find_communities, run
from infomap._options import LEGACY_SURFACE_WARNING
from infomap.result import Result

pytestmark = pytest.mark.fast

_LINKS = [(1, 2), (2, 3), (1, 3), (3, 4), (4, 5), (4, 6), (5, 6)]


# -- dense adjacency matrix: reject, don't silently misread as link rows ------


def test_run_rejects_dense_adjacency_matrix():
    np = pytest.importorskip("numpy")
    # A 3x3 triangle adjacency matrix used to run happily as 2 link rows
    # (num_nodes=2), silently partitioning a different graph.
    A = np.array([[0, 1, 1], [1, 0, 1], [1, 1, 0]])
    with pytest.raises(TypeError, match="dense adjacency matrix"):
        run(A, seed=1)


def test_run_rejects_larger_dense_matrix_with_matrix_hint():
    np = pytest.importorskip("numpy")
    A = np.ones((4, 4), dtype=int)
    np.fill_diagonal(A, 0)
    with pytest.raises(TypeError, match="dense adjacency matrix"):
        run(A, seed=1)


def test_run_still_reads_non_square_float_link_matrix_as_links():
    np = pytest.importorskip("numpy")
    # (2, 3) float link matrix: not square, so the guard leaves it alone and it
    # is read as (source, target, weight) rows.
    links = np.array([[1, 2, 1.5], [2, 3, 2.0]])
    assert isinstance(run(links, seed=1, num_trials=1), Result)


def test_run_still_reads_integer_edge_index():
    np = pytest.importorskip("numpy")
    edge_index = np.array([[0, 1, 2, 3], [1, 2, 3, 0]])
    with pytest.warns(UserWarning, match="edge index as directed"):
        assert isinstance(run(edge_index, seed=1, num_trials=1), Result)


def test_run_2x2_matrix_is_not_flagged_int_or_float():
    np = pytest.importorskip("numpy")
    # A 2x2 is too degenerate to tell an adjacency matrix from a (2, E) edge
    # index / two link rows, so the guard (N >= 3) leaves it alone: the integer
    # case routes as an edge index, the float case as two link rows. Both run.
    with pytest.warns(UserWarning, match="edge index as directed"):
        assert isinstance(run(np.array([[0, 1], [1, 0]]), seed=1), Result)
    assert isinstance(
        run(np.array([[0.0, 1.0], [1.0, 0.0]]), seed=1, num_trials=1),
        Result,
    )


# -- adapter kwargs on a link iterable point at Network.from_* ----------------


def test_run_rejects_adapter_kwarg_on_link_iterable():
    with pytest.raises(TypeError, match="link-iterable or file input"):
        run(_LINKS, weight="w", seed=1)


def test_run_link_iterable_weight_hint_points_at_tuples():
    with pytest.raises(TypeError, match="inside the tuples"):
        run(_LINKS, edge_weight=[1.0], seed=1)


def test_run_still_allows_directed_on_link_iterable():
    # `directed` is a legitimate common-tier engine flag, not an adapter kwarg,
    # so the iterable guard must not reject it.
    assert isinstance(run(_LINKS, directed=True, seed=1, num_trials=1), Result)


# -- initial_partition on a graph accepts the graph's own labels --------------


def test_run_graph_initial_partition_accepts_string_labels():
    graph = nx.Graph()
    graph.add_edges_from(
        [
            ("a", "b"),
            ("b", "c"),
            ("c", "a"),
            ("d", "e"),
            ("e", "f"),
            ("f", "d"),
            ("c", "d"),
        ]
    )
    labelled = {"a": 0, "b": 0, "c": 0, "d": 1, "e": 1, "f": 1}
    # Used to raise "must map integer node/state ids": run() now translates
    # labels to internal ids the way find_communities does.
    result = run(graph, seed=1, num_trials=1, initial_partition=labelled)
    assert isinstance(result, Result)
    # find_communities accepts the same label-keyed partition.
    communities = find_communities(graph, seed=1, initial_partition=labelled)
    assert communities


def test_run_integer_labelled_graph_initial_partition_unaffected():
    graph = nx.Graph([(0, 1), (1, 2), (2, 0), (3, 4), (4, 5), (5, 3), (2, 3)])
    result = run(graph, seed=1, num_trials=1, initial_partition={0: 0, 1: 0, 2: 0})
    assert isinstance(result, Result)


# -- Network.run takes the five common-tier keywords --------------------------


def test_network_run_accepts_common_tier_keywords():
    net = Network()
    net.add_links(_LINKS)
    result = net.run(num_trials=5, seed=1, two_level=True)
    assert isinstance(result, Result)


def test_network_run_common_tier_matches_options_carrier():
    net = Network()
    net.add_links(_LINKS)
    direct = net.run(num_trials=5, seed=1, markov_time=2.0)

    net2 = Network()
    net2.add_links(_LINKS)
    carried = net2.run(options=Options(num_trials=5, seed=1, markov_time=2.0))

    assert direct.codelength == pytest.approx(carried.codelength)


def test_network_run_keyword_overrides_options_carrier():
    net = Network()
    net.add_links(_LINKS)
    # A supplied common-tier keyword wins over the same field in the carrier.
    result = net.run(options=Options(num_trials=1, seed=999), seed=1, num_trials=5)
    assert isinstance(result, Result)


# -- run() is the canonical front door: it accepts a built engine ------------


def test_run_accepts_a_built_infomap_instance():
    im = Infomap()
    im.add_links(_LINKS)
    result = run(im, num_trials=3, seed=1)
    assert isinstance(result, Result)


def test_run_accepts_a_built_network_instance():
    net = Network()
    net.add_links(_LINKS)
    result = run(net, num_trials=3, seed=1)
    assert isinstance(result, Result)


def test_run_on_instance_matches_the_convenience_method():
    # net.run(**kw) is a thin convenience equivalent to run(net, **kw).
    net1 = Network()
    net1.add_links(_LINKS)
    net2 = Network()
    net2.add_links(_LINKS)
    assert run(net1, num_trials=5, seed=7).codelength == pytest.approx(
        net2.run(num_trials=5, seed=7).codelength
    )


def test_run_threads_the_raw_args_escape_hatch():
    # args= (raw-CLI parity) is now available on the functional front door too,
    # matching Infomap.run / Network.run.
    result = run(_LINKS, args="--num-trials 2", seed=1)
    assert isinstance(result, Result)


# -- Network.run accepts advanced overrides like its sibling run APIs --------


def test_network_run_accepts_advanced_override_without_warning():
    net = Network()
    net.add_links(_LINKS)
    with warnings.catch_warnings(record=True) as records:
        warnings.simplefilter("always")
        result = net.run(regularized=True, seed=1, num_trials=2)
    assert isinstance(result, Result)
    # A bare advanced engine kwarg forwards to Options without a deprecation,
    # exactly like the functional infomap.run() front door.
    assert not any(issubclass(r.category, LEGACY_SURFACE_WARNING) for r in records)


def test_network_run_advanced_override_matches_options_carrier():
    net1 = Network()
    net1.add_links(_LINKS)
    net2 = Network()
    net2.add_links(_LINKS)
    direct = net1.run(regularized=True, seed=1, num_trials=2)
    carried = net2.run(options=Options(regularized=True, seed=1, num_trials=2))
    assert direct.codelength == pytest.approx(carried.codelength)


def test_network_run_unknown_override_suggests_nearest():
    net = Network()
    net.add_links(_LINKS)
    with pytest.raises(TypeError, match="did you mean"):
        net.run(regularised=True)


# -- Options rejects an unknown keyword with a suggestion ---------------------


def test_options_unknown_keyword_suggests_nearest():
    with pytest.raises(TypeError, match="did you mean 'num_trials'"):
        Options(num_trial=10)


def test_options_unknown_keyword_points_at_reference():
    with pytest.raises(TypeError, match="inspect.getdoc"):
        Options(totally_made_up=1)


# -- output format string vs list --------------------------------------------


def test_options_output_single_string_rejected_with_list_hint():
    with pytest.raises(ValueError, match=r"must be a list or tuple"):
        Options(output="tree")


def test_options_output_list_accepted():
    assert Options(output=["tree", "clu"]).output == ["tree", "clu"]


# -- choice validation names the valid set (previously untested) --------------


def test_options_invalid_flow_model_names_choices():
    with pytest.raises(ValueError, match="choose one of"):
        Options(flow_model="undirectd")


def test_run_invalid_flow_model_is_value_error_not_parse_error():
    # Reaches the Options choice validator before the engine, so it is a clean
    # ValueError, not the engine's misleading NetworkParseError.
    with pytest.raises(ValueError, match="choose one of"):
        run(_LINKS, options=Options(flow_model="bogus"), seed=1)


# -- inert removed console options warn instead of silently no-op -------------


def _user_warnings(records):
    return [r for r in records if issubclass(r.category, UserWarning)]


def test_verbosity_level_via_options_warns():
    with warnings.catch_warnings(record=True) as records:
        warnings.simplefilter("always")
        run(_LINKS, seed=1, options=Options(verbosity_level=3))
    assert any("no effect" in str(r.message) for r in _user_warnings(records))


def test_verbosity_level_not_flagged_inert_when_engine_emits():
    # With silent=False the engine writes to stdout for life, where
    # verbosity_level IS effective (-v/-vv/-vvv sets the detail). Flagging it
    # "no effect" there would be the routed-DEBUG false positive (fixed in
    # test_logging) all over again, so it must stay quiet -- on the functional
    # front door and the stateful construct+run path alike.
    with warnings.catch_warnings(record=True) as records:
        warnings.simplefilter("always")
        run(_LINKS, seed=1, options=Options(verbosity_level=3, silent=False))
    assert not any(
        "verbosity_level" in str(r.message) and "no effect" in str(r.message)
        for r in _user_warnings(records)
    )

    with warnings.catch_warnings(record=True) as records:
        warnings.simplefilter("always")
        im = Infomap(options={"silent": False, "verbosity_level": 3})
        im.add_links(_LINKS)
        im.run()
    assert not any(
        "verbosity_level" in str(r.message) and "no effect" in str(r.message)
        for r in _user_warnings(records)
    )


def test_print_config_fingerprint_via_options_warns():
    with warnings.catch_warnings(record=True) as records:
        warnings.simplefilter("always")
        run(_LINKS, seed=1, options=Options(print_config_fingerprint=True))
    assert any("no effect" in str(r.message) for r in _user_warnings(records))


def test_default_console_options_do_not_warn():
    with warnings.catch_warnings(record=True) as records:
        warnings.simplefilter("always")
        run(_LINKS, seed=1, options=Options(verbosity_level=1))
    assert not any("no effect" in str(r.message) for r in _user_warnings(records))


# -- graph adapters warn when numeric edge data is not read as weights --------


def _flows_graph():
    g = nx.DiGraph()
    g.add_edge("a", "b", passengers=30)
    g.add_edge("b", "c", passengers=5)
    g.add_edge("c", "a", passengers=12)
    return g


def test_networkx_warns_when_numeric_edge_data_is_not_the_weight_key():
    # nx.from_pandas_edgelist(df, edge_attr="passengers") keeps the weights
    # under "passengers"; the default weight="weight" used to read none of them
    # and run unweighted without a word.
    with pytest.warns(UserWarning, match=r"'passengers'.*weight='passengers'"):
        run(_flows_graph(), seed=1)
    with pytest.warns(UserWarning, match="every link got weight 1"):
        find_communities(_flows_graph(), seed=1)
    with pytest.warns(UserWarning, match="no edge has a 'wieght' attribute"):
        Network.from_networkx(_flows_graph(), weight="wieght")


def test_networkx_weight_warning_is_silent_when_the_choice_is_explicit():
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        Network.from_networkx(_flows_graph(), weight="passengers")
        Network.from_networkx(_flows_graph(), weight=None)
        find_communities(_flows_graph(), weight=None, seed=1)


def test_networkx_weight_warning_ignores_non_numeric_and_missing_edge_data():
    plain = nx.path_graph(4)
    tagged = nx.Graph()
    tagged.add_edge(0, 1, color="red", observed=True)
    weighted = nx.Graph()
    weighted.add_edge(0, 1, weight=2.0, year=2021)
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        for graph in (plain, tagged, weighted):
            run(graph, seed=1)


def test_networkx_named_weight_changes_the_result_the_warning_is_about():
    # The warning is worth its noise only because the two runs differ.
    g = nx.Graph()
    for u, v, w in [(0, 1, 9), (1, 2, 9), (2, 0, 9), (2, 3, 1), (3, 4, 9)]:
        g.add_edge(u, v, strength=w)
    for u, v, w in [(4, 5, 9), (5, 3, 9), (0, 3, 5), (1, 4, 5)]:
        g.add_edge(u, v, strength=w)
    with pytest.warns(UserWarning, match="'strength'"):
        unweighted = run(g, seed=1, num_trials=5)
    weighted = run(Network.from_networkx(g, weight="strength"), seed=1, num_trials=5)
    assert weighted.codelength != pytest.approx(unweighted.codelength)


def test_igraph_warns_when_numeric_edge_attribute_is_not_named_weight():
    ig = pytest.importorskip("igraph")
    g = ig.Graph(n=3, edges=[(0, 1), (1, 2)])
    g.es["strength"] = [2.0, 3.0]
    g.es["label"] = ["x", "y"]
    with pytest.warns(UserWarning, match=r"'strength'.*edge_weights='strength'"):
        run(g, seed=1)
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        Network.from_igraph(g, edge_weights="strength")
        g.es["weight"] = [1.0, 1.0]
        run(g, seed=1)


def test_igraph_weight_warning_ignores_non_numeric_edge_attributes():
    ig = pytest.importorskip("igraph")
    g = ig.Graph(n=3, edges=[(0, 1), (1, 2)])
    g.es["label"] = ["x", "y"]
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        run(g, seed=1)


# -- run() numbers named links; the builders say what an id must be -----------

_NAMED_LINKS = [
    ("ann", "bo", 3.0),
    ("bo", "cy", 2.0),
    ("cy", "ann", 4.0),
    ("cy", "di", 1.0),
    ("di", "ed", 5.0),
    ("ed", "flo", 2.0),
    ("flo", "di", 3.0),
]
_NUMBERED_LINKS = [(0, 1, 3.0), (1, 2, 2.0), (2, 0, 4.0), (2, 3, 1.0)] + [
    (3, 4, 5.0),
    (4, 5, 2.0),
    (5, 3, 3.0),
]


def test_run_numbers_named_links_in_first_seen_order():
    named = run(_NAMED_LINKS, seed=1, num_trials=3)
    numbered = run(_NUMBERED_LINKS, seed=1, num_trials=3)
    assert named.codelength == numbered.codelength
    assert named.modules() == numbered.modules()
    assert named.names == {0: "ann", 1: "bo", 2: "cy", 3: "di", 4: "ed", 5: "flo"}


def test_run_named_links_read_back_by_name():
    result = run(_NAMED_LINKS, seed=1, num_trials=3)
    by_name = result.modules(names=True)
    assert set(by_name) == {"ann", "bo", "cy", "di", "ed", "flo"}
    assert by_name["ann"] == by_name["bo"] == by_name["cy"]
    assert by_name["di"] == by_name["ed"] == by_name["flo"]
    assert by_name["ann"] != by_name["di"]


def test_run_named_links_from_a_one_shot_iterator():
    # A generator can be read only once: the names are numbered from the
    # columns the first pass collected, not by iterating the input again.
    result = run((link for link in _NAMED_LINKS), seed=1)
    assert result.num_nodes == 6


def test_run_named_links_accept_initial_partition_by_name():
    partition = {"ann": 1, "bo": 1, "cy": 1, "di": 2, "ed": 2, "flo": 2}
    result = run(_NAMED_LINKS, initial_partition=partition, no_infomap=True)
    assert result.num_top_modules == 2
    by_name = result.modules(names=True)
    assert by_name["ann"] != by_name["di"]


def test_run_named_links_from_dataframe_rows_and_object_array():
    pd = pytest.importorskip("pandas")
    df = pd.DataFrame(_NAMED_LINKS, columns=["origin", "destination", "passengers"])
    expected = run(_NAMED_LINKS, seed=1).modules(names=True)
    assert run(df.itertuples(index=False), seed=1).modules(names=True) == expected
    assert run(df.to_numpy(), seed=1).modules(names=True) == expected


def test_run_integer_links_are_left_alone():
    result = run(_LINKS, seed=1)
    assert result.names == {}
    assert set(result.modules()) == {1, 2, 3, 4, 5, 6}
    assert result.modules(names=True) == result.modules()


def test_run_names_a_number_among_the_names_too():
    result = run([("a", 7), (7, 8), (8, "a")], seed=1)
    assert result.names == {0: "a", 1: "7", 2: "8"}


def test_run_refuses_digit_string_ids_with_the_conversion():
    # csv.reader rows: numbering "1" as some other id would let the reader
    # address the wrong node by the number in the file.
    with pytest.raises(TypeError, match=r"strings of digits.*int\(source\)"):
        run([("1", "2"), ("2", "3")])


def test_run_names_the_header_row_and_the_unconverted_weight():
    with pytest.raises(TypeError, match="got 'passengers'.*header row"):
        run([("origin", "destination", "passengers"), ("a", "b", 3)])
    with pytest.raises(TypeError, match=r"got '274'.*float\(weight\)"):
        run([("NAP", "FCO", "274")])


@pytest.mark.parametrize(
    ("links", "message"),
    [
        ([(-1, 2), (2, 3)], "integers from 0 to 4294967295, got -1"),
        ([(1.5, 2)], "got 1.5"),
        ([("a", None), ("a", "b")], r"one is missing \(None\)"),
        ([("a", float("nan"))], r"one is missing \(nan\)"),
        ([((1, 2), (1, 3))], r"got \(1, 2\)"),
    ],
)
def test_run_says_which_link_endpoint_it_cannot_read(links, message):
    with pytest.raises(TypeError, match=message):
        run(links)


def test_builders_say_that_ids_are_integers_instead_of_a_swig_dump():
    for add in (Network().add_link, Infomap().add_link):
        with pytest.raises(TypeError, match=r"got the string 'a'.*infomap\.run"):
            add("a", "b")
        with pytest.raises(TypeError, match="integers from 0 to 4294967295, got -1"):
            add(-1, 2)
        with pytest.raises(TypeError, match="weights must be numbers, got 'x'"):
            add(1, 2, "x")
    for add_links in (Network().add_links, Infomap().add_links):
        with pytest.raises(TypeError, match=r"got the string 'a' in link \('a', 'b'"):
            add_links([(1, 2), ("a", "b")])


def test_multilayer_builders_name_the_refused_value_too():
    with pytest.raises(TypeError, match="multilayer intra-link ids.*'a'") as error:
        Network().add_multilayer_intra_links([(1, "a", "b")])
    # The run(links) pointer is for first-order links only.
    assert "infomap.run" not in str(error.value)


# -- the documented recipe for scoring a partition you already have ----------


def test_no_infomap_scores_the_initial_partition_as_given():
    links = [(1, 2), (1, 3), (2, 3), (4, 5), (4, 6), (5, 6), (3, 4)]
    good = {1: 1, 2: 1, 3: 1, 4: 2, 5: 2, 6: 2}
    bad = {1: 1, 2: 2, 3: 1, 4: 2, 5: 1, 6: 2}

    scored = run(links, initial_partition=good, options=Options(no_infomap=True))

    # Nothing is optimized: the partition comes back unchanged, and its
    # codelength is the one a search reaches on these two triangles.
    assert scored.modules() == good
    assert scored.codelength == pytest.approx(run(links).codelength)
    worse = run(links, initial_partition=bad, options=Options(no_infomap=True))
    assert worse.modules() == bad
    assert worse.codelength > scored.codelength
