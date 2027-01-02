"""An explicit keyword must win over the options carrier, even at a default.

``Infomap()`` / ``Infomap.run()`` merge their per-keyword parameters with the
``options=`` carrier. The merge used to decide "did the caller pass this?" by
comparing the value against the default, so a keyword explicitly set to a value
that happens to equal the default was indistinguishable from silence and lost to
the carrier -- inverting the documented "overrides win over options" rule. The
default seed is 123, which makes ``seed=123`` precisely the value a user is most
likely to pass explicitly.

``infomap.run()`` and ``Network.run()`` were already correct, because they mark
their common-tier parameters with an unset sentinel rather than comparing values.
These tests pin all three surfaces to the same rule.
"""

from __future__ import annotations

import infomap
import pytest
from infomap import Options
from infomap._options import _merge_options

pytestmark = pytest.mark.fast

# The values a caller is most likely to pass explicitly *and* which equal their
# own default, so the old value-comparison could not see them.
_DEFAULTS = Options()

# One carrier value per common-tier field that differs from that field's default,
# so "the explicit default won" is distinguishable from "nothing happened". The
# tier itself comes from the parameter catalog, so covering all five here means a
# catalog or generator change that drops one from the common-tier handling fails
# as a test rather than as a silently wrong merge.
_COMMON_TIER_CASES = [
    pytest.param("seed", 7, id="seed"),
    pytest.param("num_trials", 5, id="num_trials"),
    pytest.param("two_level", True, id="two_level"),
    pytest.param("directed", True, id="directed"),
    pytest.param("markov_time", 2.0, id="markov_time"),
]


def _rendered(options: Options) -> str:
    return options.to_args()


@pytest.mark.parametrize(("field", "carrier_value"), _COMMON_TIER_CASES)
def test_explicit_override_equal_to_the_default_wins(field, carrier_value):
    default = getattr(_DEFAULTS, field)
    assert carrier_value != default, "the carrier value must differ from the default"

    merged, given = _merge_options(Options(**{field: carrier_value}), {field: default})

    assert getattr(merged, field) == default
    # Given, so that it also replaces what the instance was made with
    assert given == ({} if default is None else {field: default})


def test_the_carrier_value_does_not_reach_the_engine():
    merged, _ = _merge_options(Options(seed=7), {"seed": _DEFAULTS.seed})

    # The default-valued seed itself renders no flag, which is
    # behaviour-preserving: the spec defaults are generated from the engine's own
    # parameter catalog, so an elided default and an explicit one give the same
    # run. What must not survive is the carrier's value.
    assert "--seed 7" not in _rendered(merged)


def test_explicit_false_flag_overrides_a_true_carrier():
    merged, _ = _merge_options(Options(two_level=True), {"two_level": False})

    assert merged.two_level is False
    assert "--two-level" not in _rendered(merged)


def test_an_unpassed_keyword_still_defers_to_the_carrier():
    # The other half of the rule, and the one that must not regress: silence
    # means "use the carrier", so an empty override mapping changes nothing.
    merged, _ = _merge_options(Options(seed=7, two_level=True), {})

    assert merged.seed == 7
    assert merged.two_level is True


def test_the_override_reaches_the_engine(network_fixture_path):
    # End to end, on an effect that is visible in the result rather than on a
    # codelength that two seeds might coincidentally share: two_level=False is
    # the default, so the old merge dropped it and the carrier's True won,
    # collapsing a genuinely hierarchical network to two levels.
    fixture = str(network_fixture_path("unbalanced_hierarchy.net"))

    im = infomap.Infomap(options=Options(two_level=True), two_level=False, seed=1)
    im.read_file(fixture)
    explicit_false = im.run()

    carrier_only = infomap.Infomap(options=Options(two_level=True), seed=1)
    carrier_only.read_file(fixture)
    two_level = carrier_only.run()

    assert two_level.num_levels == 2
    assert explicit_false.num_levels > 2


def test_facade_and_functional_run_agree_on_the_same_call(network_fixture_path):
    # infomap.run() was already correct; the facade must now resolve the same
    # call the same way rather than differently.
    fixture = str(network_fixture_path("unbalanced_hierarchy.net"))

    im = infomap.Infomap(options=Options(two_level=True), two_level=False, seed=1)
    im.read_file(fixture)

    functional = infomap.run(
        infomap.Network.from_file(fixture),
        options=Options(two_level=True),
        two_level=False,
        seed=1,
    )

    assert im.run().num_levels == functional.num_levels


def test_the_common_tier_signature_marks_unset_parameters():
    # The mechanism, so a regeneration that drops the sentinel is caught here
    # rather than as a silently wrong merge somewhere downstream.
    import inspect

    from infomap._options import _UNSET

    for surface in (infomap.Infomap.__init__, infomap.Infomap.run):
        parameters = inspect.signature(surface).parameters
        for name in ("seed", "num_trials", "two_level", "directed", "markov_time"):
            assert parameters[name].default is _UNSET, (
                f"{surface.__qualname__}({name}=...) lost its unset sentinel"
            )


_LINKS = [(1, 2), (2, 3), (3, 1), (3, 4), (4, 5), (5, 6), (6, 4)]


def _config(given_first, given_to_run):
    im = infomap.Infomap(**given_first)
    im.add_links(_LINKS)
    result = im.run(**given_to_run)
    return {**result.provenance()["config"], "num_trials": result.num_trials}


@pytest.mark.parametrize(
    ("given_first", "given_to_run", "expected"),
    [
        ({"num_trials": 3}, {"num_trials": 1}, {"num_trials": 1}),
        ({"seed": 5}, {"seed": 123}, {"seed": 123}),
        ({"seed": 5}, {"options": {"seed": 123}}, {"seed": 123}),
        ({"seed": 5}, {"options": Options(num_trials=2)}, {"seed": 5}),
        ({"two_level": True}, {"two_level": False}, {"two_level": False}),
        ({"directed": True}, {"directed": False}, {"flow_model": "undirected"}),
        (
            {"directed": True},
            {"options": Options(flow_model="undirdir")},
            {"flow_model": "undirdir"},
        ),
        (
            {"options": Options(flow_model="undirdir")},
            {"directed": True},
            {"flow_model": "directed"},
        ),
        (
            {"options": Options(fast_hierarchical_solution=1)},
            {"options": Options(fast_hierarchical_solution=1)},
            {"fast_hierarchical_solution": 1},
        ),
        ({"args": "--num-trials 3"}, {"num_trials": 1}, {"num_trials": 1}),
        ({"args": "--directed"}, {"directed": False}, {"flow_model": "undirected"}),
        ({"directed": True}, {"directed": None}, {"flow_model": "directed"}),
        (
            {"options": {"regularized": True}},
            {"options": {"regularized": False}},
            {"regularized": False},
        ),
        (
            {"seed": 5, "directed": True},
            {"options": Options(num_trials=2).to_kwargs()},
            {"seed": 5, "flow_model": "directed", "num_trials": 2},
        ),
        ({"args": "--two-level"}, {"two_level": False}, {"two_level": False}),
        ({"num_trials": 3}, {"args": "--num-trials 2"}, {"num_trials": 2}),
        ({}, {"args": "--num-trials 2", "num_trials": 1}, {"num_trials": 1}),
    ],
)
def test_what_is_given_to_run_replaces_what_the_instance_was_made_with(
    given_first, given_to_run, expected
):
    config = _config(given_first, given_to_run)

    assert {name: config[name] for name in expected} == expected


def test_an_option_of_one_run_is_not_kept_for_the_next():
    im = infomap.Infomap(num_trials=3)
    im.add_links(_LINKS)

    assert im.run(num_trials=1).num_trials == 1
    assert im.run().num_trials == 3


def test_an_option_wins_over_args_in_the_functional_run():
    result = infomap.run(_LINKS, args="--num-trials 3", num_trials=1)

    assert result.num_trials == 1


@pytest.mark.parametrize("name", Options().to_kwargs())
def test_an_option_given_at_its_default_changes_nothing(name):
    default = getattr(Options(), name)
    expected = infomap.run(_LINKS)

    result = infomap.run(_LINKS, options={name: default})

    assert result.codelength == expected.codelength
    assert result.provenance()["config"] == expected.provenance()["config"]


def test_all_options_of_to_kwargs_say_what_the_options_say():
    options = Options(num_trials=2, markov_time=2.0)
    network = infomap.Network.from_hyperedges([[1, 2, 3], [3, 4, 5]])

    for given in (options.to_kwargs(), {"options": options.to_kwargs()}):
        result = network.run(**given)
        expected = network.run(options=options)
        assert result.provenance()["args"] == expected.provenance()["args"]
