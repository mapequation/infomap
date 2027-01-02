"""Guard: the SWIG-compiled engine is reached only through infomap._core.Core,
and Infomap no longer inherits the SWIG wrapper."""

import pytest
from infomap import Infomap
from infomap._bindings import InfomapWrapper
from infomap._core import Core, NetworkInput


@pytest.mark.fast
def test_core_wraps_a_single_swig_instance():
    core = Core("--silent", NetworkInput("--silent"))
    assert isinstance(core._im, InfomapWrapper)


@pytest.mark.fast
def test_core_forwards_unknown_attributes_to_swig():
    network_input = NetworkInput("--silent --no-file-output")
    core = Core("--silent --no-file-output", network_input)
    # addLink/codelength are SWIG methods; they must be reachable through
    # NetworkInput and Core.
    network_input.addLink(0, 1, 1.0)
    core.run("")
    assert core.codelength() >= 0.0


@pytest.mark.fast
def test_core_does_not_recurse_before_init():
    # __getattr__ must not blow up looking for _im before it is set.
    with pytest.raises(AttributeError):
        Core.__new__(Core).codelength
    with pytest.raises(AttributeError):
        NetworkInput.__new__(NetworkInput).addLink


@pytest.mark.fast
def test_infomap_does_not_inherit_swig():
    assert not issubclass(Infomap, InfomapWrapper), (
        "Infomap must compose Core, not inherit the SWIG wrapper."
    )
