"""What 3.0 removed from ``Infomap``, and what replaces each part of it.

A reader who upgrades past several releases meets 3.0 without having seen a
warning, so a removed name does not just go missing: it raises an error that
says what to write instead.
"""

from __future__ import annotations

import difflib
from typing import Any

from ._options import _OPTION_TABLE

# Members that read a result, which only the ``Result`` of a run does now.
_RESULT_MEMBERS = {
    "codelength": "result.codelength",
    "codelengths": "result.codelengths",
    "elapsed_time": "result.elapsed_time",
    "get_modules": "result.modules()",
    "get_multilevel_modules": "result.multilevel_modules()",
    "modules": "result.modules()",
    "multilevel_modules": "result.multilevel_modules()",
    "get_tree": "result.tree()",
    "get_nodes": "result.nodes()",
    "tree": "result.tree(states=True)",
    "physical_tree": "result.tree(states=False)",
    "leaf_modules": "result.leaf_modules()",
    "nodes": "result.nodes(states=True)",
    "physical_nodes": "result.nodes(states=False)",
    "get_dataframe": "result.to_dataframe()",
    "to_dataframe": "result.to_dataframe()",
    "get_name": "result.names[node_id]",
    "get_names": "result.names",
    "names": "result.names",
    "get_state_names": "result.state_names",
    "state_names": "result.state_names",
    "get_links": "result.links()",
    "links": "result.links()",
    "flow_links": 'result.links(data="flow")',
    "num_top_modules": "result.num_top_modules",
    "num_non_trivial_top_modules": "result.num_non_trivial_top_modules",
    "num_leaf_modules": "result.num_leaf_modules",
    "get_effective_num_modules": "result.effective_num_modules()",
    "effective_num_top_modules": "result.effective_num_top_modules",
    "effective_num_leaf_modules": "result.effective_num_leaf_modules",
    "max_depth": "result.num_levels",
    "num_levels": "result.num_levels",
    "have_memory": "result.have_memory",
    "index_codelength": "result.index_codelength",
    "module_codelength": "result.module_codelength",
    "one_level_codelength": "result.one_level_codelength",
    "relative_codelength_savings": "result.relative_codelength_savings",
    "entropy_rate": "result.entropy_rate",
    "meta_codelength": "result.meta_codelength",
    "meta_entropy": "result.meta_entropy",
}

# Members that are another call now.
_CALLS = {
    "from_options": "use infomap.run(graph, options=options)",
    "from_scipy_sparse_matrix": (
        "use Network.from_scipy_sparse_matrix(matrix) or infomap.run(matrix)"
    ),
    "from_edge_index": (
        "use Network.from_edge_index(edge_index) or infomap.run(edge_index)"
    ),
    "run_with_options": "use im.run(options=options)",
}


def missing_member_error(name: str) -> AttributeError:
    """The error for a member that ``Infomap`` does not have."""
    if name in _RESULT_MEMBERS:
        return AttributeError(
            f"Infomap.{name} was removed in 3.0: read {_RESULT_MEMBERS[name]} "
            "from the Result that im.run() returns."
        )
    if name in _CALLS:
        return AttributeError(f"Infomap.{name} was removed in 3.0: {_CALLS[name]}.")
    return AttributeError(f"'Infomap' object has no attribute {name!r}")


def reject_removed_keywords(call: str, keywords: dict[str, Any]) -> None:
    """Raise a ``TypeError`` for keywords that ``call`` does not take.

    An engine option gets the call to write instead, with the values given.
    """
    if not keywords:
        return
    carried, advice = {}, []
    for name, value in keywords.items():
        spec = _OPTION_TABLE.get(name)
        if spec is None:
            advice.append(_unknown_keyword(name))
        elif spec.action in ("keep", "alias"):
            carried[name] = value
        else:
            advice.append(f"{name!r}: {spec.replacement}")
    if carried:
        arguments = ", ".join(f"{name}={value!r}" for name, value in carried.items())
        advice.insert(0, f"Write {call}(options=Options({arguments})).")
    names = ", ".join(repr(name) for name in keywords)
    raise TypeError(f"{call}() does not take {names} in 3.0. " + " ".join(advice))


def _unknown_keyword(name: str) -> str:
    if name == "pretty":
        return "'pretty' had no effect: leave it out."
    near = difflib.get_close_matches(name, _OPTION_TABLE, n=1)
    hint = f" (did you mean {near[0]!r}?)" if near else ""
    return f"{name!r} is not an option{hint}: see inspect.getdoc(infomap.Options)."
