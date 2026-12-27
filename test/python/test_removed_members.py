"""The ``Infomap`` members that 3.0 removed say what replaces them."""

from __future__ import annotations

import re

import pytest
from infomap import Infomap, Options, run
from infomap._options import _COMMON_TIER_FIELDS, _OPTION_TABLE
from infomap._removed import _CALLS, _RESULT_MEMBERS

pytestmark = pytest.mark.fast


@pytest.fixture(scope="module")
def result():
    return run([(0, 1), (1, 2), (2, 0), (2, 3), (3, 4), (4, 5), (5, 3)], seed=1)


@pytest.mark.parametrize("name", sorted({**_RESULT_MEMBERS, **_CALLS}))
def test_removed_name_says_what_replaces_it(name):
    replacement = {**_RESULT_MEMBERS, **_CALLS}[name]
    im = Infomap()
    assert not hasattr(im, name)
    for owner in (im, Infomap):
        with pytest.raises(AttributeError, match=re.escape(replacement)) as error:
            getattr(owner, name)
        assert f"Infomap.{name} was removed in 3.0" in str(error.value)


@pytest.mark.parametrize("name", sorted(_RESULT_MEMBERS))
def test_replacement_can_be_read_from_a_result(name, result):
    expression = _RESULT_MEMBERS[name]
    if "to_dataframe" in expression:
        pytest.importorskip("pandas")
    if expression == "result.names[node_id]":
        expression = "result.names"
    eval(expression, {"result": result})


@pytest.mark.parametrize("owner", [Infomap, Infomap()])
def test_unknown_name_is_an_ordinary_attribute_error(owner):
    with pytest.raises(AttributeError, match="has no attribute 'no_such_name'"):
        owner.no_such_name


def _message(call, **keywords):
    with pytest.raises(TypeError) as error:
        call(**keywords)
    return str(error.value)


@pytest.mark.parametrize("name", sorted(set(_OPTION_TABLE) - _COMMON_TIER_FIELDS))
def test_removed_keyword_says_what_replaces_it(name):
    spec = _OPTION_TABLE[name]
    for call, method in (("Infomap", Infomap), ("run", Infomap().run)):
        message = _message(method, **{name: spec.default})
        assert message.startswith(f"{call}() does not take {name!r} in 3.0.")
        if spec.replacement:
            assert spec.replacement in message
        else:
            assert f"{call}(options=Options({name}={spec.default!r}))" in message


def test_the_call_in_the_error_can_be_pasted():
    message = _message(Infomap, regularized=True, multilayer_relax_rate=0.2)
    call = "Infomap(options=Options(regularized=True, multilayer_relax_rate=0.2))"
    assert f"Write {call}." in message
    im = eval(call, {"Infomap": Infomap, "Options": Options})
    assert im.options.regularized
    assert im.options.multilayer_relax_rate == 0.2


def test_keyword_that_never_was_gets_a_suggestion():
    assert "did you mean 'num_trials'?" in _message(Infomap, num_trial=3)
    assert "had no effect: leave it out" in _message(Infomap().run, pretty=True)


@pytest.mark.parametrize("method", [Infomap, Infomap().run])
def test_options_are_not_positional(method):
    with pytest.raises(TypeError, match="positional"):
        method("--silent", None, True)


def test_options_and_a_mapping_configure_alike():
    given = {"regularized": True, "flow_model": "directed", "num_trials": 3}
    by_object = Infomap(options=Options(**given), seed=5)
    by_mapping = Infomap(options=given, seed=5)
    assert by_object.options == by_mapping.options
    assert by_object._core.getConfig().parsedString == (
        by_mapping._core.getConfig().parsedString
    )
    assert by_object.options.seed == 5
