"""The ``Infomap`` members that 3.0 removed say what replaces them."""

from __future__ import annotations

import re

import pytest
from infomap import Infomap, run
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
