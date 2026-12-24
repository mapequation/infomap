"""A run must not change what the next run computes.

One ``Infomap`` object can be built, run, changed and run again. The engine
keeps state between those calls: the links in the form the last run built
them, counters, and what the flow wrote back on the nodes. Each piece of that
state has to be undone or rebuilt when the network changes, and a missed one
shows only for some order of calls.

The state machine below draws such an order: ``add_link``, ``remove_link``,
``add_node`` and ``run`` on one object. At every ``run`` it replays the same
changes, without the runs in between, on a new object and compares the two.
The runs use ``--no-infomap``, so they compare the flow and the one-level
codelength, which do not depend on the search or its seed:

- both runs succeed, or both are refused;
- they hold the same nodes, with the same flow on each;
- they report the same codelength.

Hypothesis shrinks a failing order to its shortest form and prints it as a
test to paste.
"""

from __future__ import annotations

import math

import pytest
from hypothesis import HealthCheck, settings
from hypothesis import strategies as st
from hypothesis.stateful import RuleBasedStateMachine, initialize, rule
from infomap import Infomap

TOLERANCE = 1e-10

FLOWS = (
    "",
    "--directed",
    "--directed --to-nodes",
    "--directed --recorded-teleportation",
    "--directed --recorded-teleportation --to-nodes",
    "--flow-model undirdir",
    "--flow-model outdirdir",
    "--flow-model rawdir",
    "--regularized",
    "--directed --regularized",
    "--use-node-weights-as-flow",
)

node_ids = st.integers(1, 8)
link_weights = st.sampled_from([1.0, 0.5, 3.0, 1e-9, 0.0])
node_weights = st.sampled_from([1.0, 0.25, 4.0])


def _run(im: Infomap):
    """The flow per node and the codelength, or the error that refused the run."""
    try:
        result = im.run()
    except Exception as error:  # noqa: BLE001 -- any refusal is compared by its type
        return type(error).__name__
    return {node.node_id: node.flow for node in result.nodes()}, result.codelength


class CallSequences(RuleBasedStateMachine):
    def __init__(self):
        super().__init__()
        self.flags = ""
        self.im = Infomap("--silent --no-infomap")
        self.changes: list[tuple] = []

    @initialize(flow=st.sampled_from(FLOWS))
    def choose_flow(self, flow):
        self.flags = f"{flow} --silent --no-infomap"
        self.im = Infomap(self.flags)

    def _apply(self, im: Infomap, change: tuple) -> None:
        kind, *args = change
        if kind == "add_link":
            im.add_link(*args)
        elif kind == "remove_link":
            im.remove_link(*args)
        else:
            im.add_node(args[0], teleportation_weight=args[1])

    def _change(self, *change) -> None:
        self.changes.append(change)
        self._apply(self.im, change)

    @rule(u=node_ids, v=node_ids, weight=link_weights)
    def add_link(self, u, v, weight):
        self._change("add_link", u, v, weight)

    @rule(u=node_ids, v=node_ids)
    def remove_link(self, u, v):
        self._change("remove_link", u, v)

    @rule(node=st.integers(1, 10), weight=node_weights)
    def add_node(self, node, weight):
        self._change("add_node", node, weight)

    @rule()
    def run(self):
        got = _run(self.im)
        fresh = Infomap(self.flags)
        for change in self.changes:
            self._apply(fresh, change)
        want = _run(fresh)

        if isinstance(got, str) or isinstance(want, str):
            assert got == want, f"after earlier runs: {got}, built in one go: {want}"
            return
        flow, codelength = got
        fresh_flow, fresh_codelength = want
        assert flow.keys() == fresh_flow.keys()
        for node, value in fresh_flow.items():
            assert math.isclose(flow[node], value, rel_tol=0, abs_tol=TOLERANCE), (
                f"flow of node {node} after earlier runs: {flow[node]}, built in one go: {value}"
            )
        assert math.isclose(codelength, fresh_codelength, rel_tol=0, abs_tol=TOLERANCE)


FAST = settings(
    max_examples=200,
    stateful_step_count=20,
    derandomize=True,
    database=None,
    deadline=None,
    suppress_health_check=[HealthCheck.too_slow],
)
SLOW = settings(FAST, max_examples=3000, stateful_step_count=40, derandomize=False)


class TestCallSequences(CallSequences.TestCase):
    settings = FAST


@pytest.mark.slow
class TestCallSequencesSlow(CallSequences.TestCase):
    settings = SLOW
