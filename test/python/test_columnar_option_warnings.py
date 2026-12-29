"""Which options a run with ``--columnar`` says that it ignores.

The columnar engine sums ``--entropy-corrected``, ``--preferred-number-of-modules`` and
``--meta-data`` as corrections on top of whichever objective the input selects, so the
warnings that one of them is left out (test_objective_option_warnings.py) would contradict
the codelength it reports. The exception is ``--no-infomap`` without an input partition: the
tree then has no modules, the objective of the tree engine scores it, and the entropy term is as
inert there as without ``--columnar``.
"""

from __future__ import annotations

import logging

import pytest
from infomap import Infomap, Result

pytestmark = pytest.mark.fast

ENTROPY_WARNING = "--entropy-corrected has no effect on this run"
PREFERRED_WARNING = "--preferred-number-of-modules has no effect on this run"
META_PRECEDENCE_WARNING = "--meta-data takes precedence over higher-order input"


class _ListHandler(logging.Handler):
    def __init__(self) -> None:
        super().__init__(level=logging.DEBUG)
        self.messages: list[str] = []

    def emit(self, record: logging.LogRecord) -> None:
        self.messages.append(record.getMessage())


@pytest.fixture
def engine_messages():
    logger = logging.getLogger("infomap")
    handler = _ListHandler()
    logger.addHandler(handler)
    old_level = logger.level
    logger.setLevel(logging.DEBUG)
    yield handler.messages
    logger.removeHandler(handler)
    logger.setLevel(old_level)


def _run_states(initial_partition: dict[int, int] | None = None, **kwargs) -> Result:
    im = Infomap(num_trials=1, **kwargs)
    im.add_state_node(1, 1)
    im.add_state_node(2, 2)
    im.add_state_node(3, 1)
    im.add_state_node(4, 3)
    im.add_link(1, 2)
    im.add_link(2, 3)
    im.add_link(3, 4)
    im.add_link(1, 4)
    return im.run(initial_partition=initial_partition)


def _run_ordinary(**kwargs) -> None:
    im = Infomap(num_trials=1, **kwargs)
    im.add_link(1, 2)
    im.add_link(2, 3)
    im.add_link(1, 3)
    im.add_link(3, 4)
    im.add_link(4, 5)
    im.add_link(5, 3)
    im.run()


def _matching(messages: list[str], needle: str) -> list[str]:
    return [message for message in messages if needle in message]


@pytest.mark.parametrize("columnar", [False, True])
def test_only_the_columnar_engine_scores_meta_data_and_physical_nodes(
    engine_messages, tmp_path, columnar
):
    meta = tmp_path / "const.meta"
    meta.write_text("1 1\n2 1\n3 1\n4 1\n")

    _run_states(columnar=columnar, meta_data=str(meta))

    warned = _matching(engine_messages, META_PRECEDENCE_WARNING)
    assert bool(warned) != columnar


# Each option at a value that moves this network's columnar codelength: the columnar search
# returns one module here, so a preference for one module would be applied and still cost
# nothing.
OBJECTIVE_OPTIONS = [
    pytest.param({"entropy_corrected": True}, ENTROPY_WARNING, id="entropy-corrected"),
    pytest.param(
        {"preferred_number_of_modules": 2},
        PREFERRED_WARNING,
        id="preferred-number-of-modules",
    ),
]


@pytest.mark.parametrize(("option", "warning"), OBJECTIVE_OPTIONS)
def test_columnar_engine_applies_the_option_on_state_input(
    engine_messages, option, warning
):
    # The check used to ask the objective of the tree engine even under --columnar, so it
    # warned "has no effect" next to a codelength the option had just changed.
    baseline = _run_states(columnar=True)
    applied = _run_states(columnar=True, **option)

    assert applied.codelength != pytest.approx(baseline.codelength)
    assert not _matching(engine_messages, warning)


@pytest.mark.parametrize(("option", "warning"), OBJECTIVE_OPTIONS)
def test_object_oriented_engine_warning_is_true_on_state_input(
    engine_messages, option, warning
):
    # The other half of the test above, on the same input and the same option values: here
    # the option leaves the codelength where it was, which is what the warning says. Neither
    # test can then pass because the option happens to be inert on this network.
    baseline = _run_states()
    ignored = _run_states(**option)

    assert ignored.codelength == pytest.approx(baseline.codelength)
    assert _matching(engine_messages, warning)


@pytest.mark.parametrize("columnar", [False, True])
def test_only_the_columnar_engine_ignores_the_core_limits(engine_messages, columnar):
    _run_ordinary(
        columnar=columnar,
        core_loop_limit=5,
        core_level_limit=1,
        core_loop_codelength_threshold=1e-6,
    )

    for option in (
        "core-loop-limit",
        "core-level-limit",
        "core-loop-codelength-threshold",
    ):
        warned = _matching(engine_messages, f"--{option} has no effect on this run")
        assert bool(warned) == columnar


# --no-infomap without an input partition scores the tree with no modules. The columnar stack
# cannot hold that, so the objective of the tree engine scores it, and there the two options part
# ways: the fallback adds the module-count penalty by hand, but not the entropy term.
def test_columnar_scoring_without_a_partition_warns_about_the_entropy_correction(
    engine_messages,
):
    baseline = _run_states(columnar=True, no_infomap=True)
    ignored = _run_states(columnar=True, no_infomap=True, entropy_corrected=True)

    assert ignored.codelength == pytest.approx(baseline.codelength)
    assert _matching(engine_messages, ENTROPY_WARNING)


def test_columnar_scoring_without_a_partition_applies_the_module_preference(
    engine_messages,
):
    baseline = _run_states(columnar=True, no_infomap=True)
    applied = _run_states(columnar=True, no_infomap=True, preferred_number_of_modules=2)

    assert applied.codelength != pytest.approx(baseline.codelength)
    assert not _matching(engine_messages, PREFERRED_WARNING)


def test_columnar_scoring_of_an_input_partition_applies_the_entropy_correction(
    engine_messages,
):
    # With a partition the tree has modules and the columnar stack scores it: the input decides
    # whether the fallback is reached, not --no-infomap.
    partition = {1: 1, 2: 1, 3: 2, 4: 2}
    baseline = _run_states(partition, columnar=True, no_infomap=True)
    applied = _run_states(
        partition, columnar=True, no_infomap=True, entropy_corrected=True
    )

    assert applied.codelength != pytest.approx(baseline.codelength)
    assert not _matching(engine_messages, ENTROPY_WARNING)
