"""The properties of test_network_properties, on networks of hundreds of nodes.

A network of ten nodes gives a tree of two levels and a search that is over in
one pass. The modules of modules, the moves of whole modules and the tuning
loops only run when there is something to build them from. The networks here
have up to 600 nodes with planted groups inside planted supergroups, and the
search returns trees of two to eight levels on them.

``network_strategies`` draws the shape of each network and a seed; the links
follow from those, so a failing example is a few numbers and shrinks toward a
small, sparse, unweighted network.

Besides the properties checked on the small networks, the flow of the tree
must add up: the leaves sum to 1, and each module holds the flow of its
children.
"""

from __future__ import annotations

import tempfile
from collections import defaultdict
from pathlib import Path

import pytest
from hypothesis import HealthCheck, given, settings
from infomap import run
from network_strategies import STRUCTURED_KINDS, GeneratedNetwork
from test_network_properties import THREADS, check_properties, each_engine, searches

FLOW_TOLERANCE = 1e-9

FAST = settings(
    max_examples=100,
    derandomize=True,
    database=None,
    deadline=None,
    suppress_health_check=[HealthCheck.too_slow, HealthCheck.data_too_large],
)
SLOW = settings(FAST, max_examples=1500, derandomize=False)


def check_tree_flow(net: GeneratedNetwork, search: dict) -> int:
    """Check that the flow adds up through the tree; return its depth."""
    with tempfile.TemporaryDirectory() as tmp:
        path, options = net.write(Path(tmp))
        result = run(str(path), silent=True, **search, **options, **THREADS)
        flow_below: dict[tuple[int, ...], float] = defaultdict(float)
        module_flow: dict[tuple[int, ...], float] = {}
        children: dict[tuple[int, ...], set[int]] = defaultdict(set)
        depth = 0
        for node in result.tree(states=net.has_states):
            path_ = tuple(node.path)
            if path_:
                children[path_[:-1]].add(path_[-1])
            if node.is_leaf:
                depth = max(depth, len(path_))
                for level in range(len(path_)):
                    flow_below[path_[:level]] += node.flow
            else:
                module_flow[path_] = node.flow
        assert flow_below[()] == pytest.approx(1.0, abs=FLOW_TOLERANCE)
        for module, flow in module_flow.items():
            assert flow == pytest.approx(flow_below[module], abs=FLOW_TOLERANCE), module
        for module, numbers in children.items():
            assert numbers == set(range(1, len(numbers) + 1)), module
        return depth


@pytest.mark.fast
@each_engine
@pytest.mark.parametrize("kind", STRUCTURED_KINDS)
def test_properties_of_structured_networks(kind, columnar):
    depths = []

    @FAST
    @given(net=STRUCTURED_KINDS[kind](), search=searches)
    def check(net, search):
        search = {**search, "columnar": columnar}
        check_properties(net, search)
        if not search["two_level"]:
            depths.append(check_tree_flow(net, search))

    check()
    # Without a tree of more than two levels among the examples, the test has
    # stopped reaching what it is for.
    assert max(depths) > 2, depths


@pytest.mark.slow
@each_engine
@pytest.mark.parametrize("kind", STRUCTURED_KINDS)
def test_properties_of_structured_networks_sweep(kind, columnar):
    @SLOW
    @given(net=STRUCTURED_KINDS[kind](), search=searches)
    def check(net, search):
        search = {**search, "columnar": columnar}
        check_properties(net, search)
        check_tree_flow(net, search)

    check()
