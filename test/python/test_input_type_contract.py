"""One value, many types: every way in gives the same network, or refuses.

A link is three numbers, but Python has many types for each of them (``int``,
``numpy.int32``, ``float``, ``Fraction``, an array of ``>f4``) and Infomap has
many ways in (``add_link``, ``add_links`` with rows or an array, ``infomap.run``,
the NetworkX, igraph, SciPy and edge-index adapters). Each way in converts the
value by itself, so each pairing of a type and a way in is a place where a value
can change on the way to the engine.

The contract checked here has two parts, and no pairing is exempt:

* a value the engine can hold arrives unchanged, or the call is refused;
* a value the engine cannot hold (a fractional or negative id, a weight that is
  not a finite real number) is refused.

Refused means an exception of one of the types in ``REFUSALS``. Reading the value
as some other value and carrying on is the failure, whichever value it becomes.
"""

from __future__ import annotations

import warnings
from decimal import Decimal
from fractions import Fraction

import infomap
import pytest
from infomap import Infomap, Network, Options

np = pytest.importorskip("numpy")

pytestmark = pytest.mark.fast

# Flow straight from the link weights and no search: the result holds the network
# as the engine read it, and nothing else.
OPTIONS = Options(silent=True, no_infomap=True, flow_model="rawdir")

# Weights that every floating-point type down to 16 bits holds exactly.
LINKS = [(0, 1, 1.0), (1, 2, 2.5), (2, 0, 1.0), (2, 3, 4.0), (3, 4, 0.5), (4, 2, 1.0)]
UNWEIGHTED = [(source, target, 1.0) for source, target, _ in LINKS]

REFUSALS = (TypeError, ValueError, OverflowError, RuntimeError)


def network_of(result):
    """The nodes and links of a result, in an order that does not depend on input."""
    return (
        sorted(node.node_id for node in result.nodes()),
        sorted(result.links()),
    )


# The ways in that take links as rows. Each takes any iterable of rows.


def _network_add_link(rows):
    network = Network()
    for row in rows:
        network.add_link(*row)
    return network.run(options=OPTIONS)


def _network_add_links(rows):
    return Network().add_links(list(rows)).run(options=OPTIONS)


def _network_add_links_generator(rows):
    return Network().add_links(row for row in list(rows)).run(options=OPTIONS)


def _infomap_add_link(rows):
    im = Infomap(options={"no_infomap": True, "flow_model": "rawdir"})
    for row in rows:
        im.add_link(*row)
    return im.run()


def _infomap_add_links(rows):
    im = Infomap(options={"no_infomap": True, "flow_model": "rawdir"})
    im.add_links(list(rows))
    return im.run()


def _run_links(rows):
    return infomap.run(list(rows), options=OPTIONS)


ROW_ENTRIES = {
    "Network.add_link": _network_add_link,
    "Network.add_links": _network_add_links,
    "Network.add_links(generator)": _network_add_links_generator,
    "Infomap.add_link": _infomap_add_link,
    "Infomap.add_links": _infomap_add_links,
    "infomap.run": _run_links,
}


def _add_links_array(array):
    return Network().add_links(array).run(options=OPTIONS)


EXPECTED = network_of(_network_add_link(LINKS))
EXPECTED_UNWEIGHTED = network_of(_network_add_link(UNWEIGHTED))


def same_or_refused(build, expected, what):
    """Run ``build``; fail if it reads another network than ``expected``."""
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        try:
            got = network_of(build())
        except REFUSALS:
            return False
    assert got == expected, f"{what} was read as another network"
    return True


def must_refuse(build, what):
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        try:
            got = network_of(build())
        except REFUSALS:
            return
    pytest.fail(f"{what} was accepted and read as {got}")


def test_the_reference_network_is_the_one_entered():
    nodes, links = EXPECTED
    assert nodes == [0, 1, 2, 3, 4]
    assert links == sorted(LINKS)


# Scalar types, through the ways in that take rows.

INTEGER_TYPES = {
    "int": int,
    "numpy.int8": np.int8,
    "numpy.int16": np.int16,
    "numpy.int32": np.int32,
    "numpy.int64": np.int64,
    "numpy.uint8": np.uint8,
    "numpy.uint16": np.uint16,
    "numpy.uint32": np.uint32,
    "numpy.uint64": np.uint64,
    "numpy.intp": np.intp,
}

# Types that are not integers but hold these ids exactly.
WHOLE_NUMBER_TYPES = {
    "float": float,
    "numpy.float32": np.float32,
    "numpy.float64": np.float64,
    "Fraction": Fraction,
    "Decimal": Decimal,
}

WEIGHT_TYPES = {
    "float": float,
    "numpy.float16": np.float16,
    "numpy.float32": np.float32,
    "numpy.float64": np.float64,
    "numpy.longdouble": np.longdouble,
    "Fraction": Fraction,
    "Decimal": Decimal,
}


@pytest.mark.parametrize("entry", ROW_ENTRIES)
@pytest.mark.parametrize("id_type", INTEGER_TYPES)
def test_every_integer_type_is_the_same_id(entry, id_type):
    convert = INTEGER_TYPES[id_type]
    rows = [
        (convert(source), convert(target), weight) for source, target, weight in LINKS
    ]
    got = network_of(ROW_ENTRIES[entry](rows))
    assert got == EXPECTED, f"{id_type} ids through {entry}"


@pytest.mark.parametrize("entry", ROW_ENTRIES)
@pytest.mark.parametrize("id_type", WHOLE_NUMBER_TYPES)
def test_a_whole_number_of_another_type_is_that_id_or_refused(entry, id_type):
    convert = WHOLE_NUMBER_TYPES[id_type]
    rows = [
        (convert(source), convert(target), weight) for source, target, weight in LINKS
    ]
    same_or_refused(
        lambda: ROW_ENTRIES[entry](rows), EXPECTED, f"{id_type} ids through {entry}"
    )


@pytest.mark.parametrize("entry", ROW_ENTRIES)
@pytest.mark.parametrize("weight_type", WEIGHT_TYPES)
def test_every_real_type_is_the_same_weight(entry, weight_type):
    convert = WEIGHT_TYPES[weight_type]
    rows = [(source, target, convert(weight)) for source, target, weight in LINKS]
    same_or_refused(
        lambda: ROW_ENTRIES[entry](rows),
        EXPECTED,
        f"{weight_type} weights through {entry}",
    )


@pytest.mark.parametrize("entry", ROW_ENTRIES)
@pytest.mark.parametrize("weight_type", ["int", "numpy.int32", "numpy.uint8", "bool"])
def test_an_integer_weight_is_that_weight(entry, weight_type):
    convert = {**INTEGER_TYPES, "bool": bool}[weight_type]
    rows = [(source, target, convert(1)) for source, target, _ in LINKS]
    same_or_refused(
        lambda: ROW_ENTRIES[entry](rows),
        EXPECTED_UNWEIGHTED,
        f"{weight_type} weights through {entry}",
    )


BAD_IDS = {
    "fractional float": 1.5,
    "fractional numpy.float64": np.float64(1.5),
    "fractional Fraction": Fraction(3, 2),
    "fractional Decimal": Decimal("1.5"),
    "negative": -1,
    "negative numpy.int64": np.int64(-1),
    "one past the largest id": 2**32,
    "one past the largest id as numpy.uint64": np.uint64(2**32),
    "nan": float("nan"),
    "infinity": float("inf"),
    "str": "1",
    "None": None,
    "complex": 1 + 0j,
}

BAD_WEIGHTS = {
    "negative": -1.0,
    "negative numpy.float32": np.float32(-1.0),
    "nan": float("nan"),
    "numpy nan": np.float64("nan"),
    "infinity": float("inf"),
    "minus infinity": float("-inf"),
    "str": "1.0",
    "None": None,
    "complex": 1 + 2j,
}


@pytest.mark.parametrize("entry", ROW_ENTRIES)
@pytest.mark.parametrize("position", ["source", "target"])
@pytest.mark.parametrize("bad", BAD_IDS)
def test_a_value_that_is_no_id_is_refused(entry, position, bad):
    if bad == "str" and entry == "infomap.run":
        pytest.skip("infomap.run takes links between labels, and a str is a label")
    row = (BAD_IDS[bad], 2, 1.0) if position == "source" else (2, BAD_IDS[bad], 1.0)
    must_refuse(
        lambda: ROW_ENTRIES[entry]([*LINKS, row]),
        f"A {bad} {position} id through {entry}",
    )


@pytest.mark.parametrize("entry", ROW_ENTRIES)
@pytest.mark.parametrize("bad", BAD_WEIGHTS)
def test_a_value_that_is_no_weight_is_refused(entry, bad):
    must_refuse(
        lambda: ROW_ENTRIES[entry]([*LINKS, (0, 3, BAD_WEIGHTS[bad])]),
        f"A {bad} weight through {entry}",
    )


def test_the_largest_id_is_an_id():
    largest = 2**32 - 1
    for entry, build in ROW_ENTRIES.items():
        nodes, links = network_of(build([(0, largest, 1.0)]))
        assert nodes == [0, largest], entry
        assert links == [(0, largest, 1.0)], entry
    for dtype in ("uint32", "int64", "uint64", "float64"):
        nodes, _ = network_of(_add_links_array(np.array([[0, largest]], dtype=dtype)))
        assert nodes == [0, largest], dtype


# Arrays: every dtype in both byte orders, in every memory layout.

ARRAY_DTYPES = [
    *(order + kind for order in "<>" for kind in ("i2", "i4", "i8", "u2", "u4", "u8")),
    *(order + kind for order in "<>" for kind in ("f2", "f4", "f8", "c8", "c16")),
    "i1",
    "u1",
    "longdouble",
    "object",
]


def _c_order(array):
    return np.ascontiguousarray(array)


def _fortran_order(array):
    return np.asfortranarray(array)


def _every_other_element(array):
    rows, columns = array.shape
    wide = np.zeros((2 * rows, 2 * columns), dtype=array.dtype)
    wide[::2, ::2] = array
    return wide[::2, ::2]


def _backwards_in_memory(array):
    return array[::-1, ::-1][::-1, ::-1].copy()[::-1][::-1]


def _read_only(array):
    array = array.copy()
    array.setflags(write=False)
    return array


def _unaligned(array):
    """The same values at an odd address, so no element is aligned."""
    array = np.ascontiguousarray(array)
    raw = bytearray(array.nbytes + 1)
    shifted = np.frombuffer(raw, dtype=array.dtype, count=array.size, offset=1)
    shifted = shifted.reshape(array.shape)
    shifted[...] = array
    return shifted


LAYOUTS = {
    "C order": _c_order,
    "Fortran order": _fortran_order,
    "every other element": _every_other_element,
    "reversed twice": _backwards_in_memory,
    "read-only": _read_only,
    "unaligned": _unaligned,
}


@pytest.mark.parametrize("layout", LAYOUTS)
@pytest.mark.parametrize("dtype", ARRAY_DTYPES)
@pytest.mark.parametrize("columns", [2, 3])
def test_a_link_array_of_any_dtype_and_layout_is_the_same_links(dtype, layout, columns):
    if columns == 3 and np.dtype(dtype).kind in "iub":
        # 2.5 and 0.5 are not integers: these dtypes cannot hold the weights.
        links, expected = np.array(UNWEIGHTED), EXPECTED_UNWEIGHTED
    elif columns == 3:
        links, expected = np.array(LINKS), EXPECTED
    else:
        links, expected = np.array(LINKS)[:, :2], EXPECTED_UNWEIGHTED
    if dtype == "object" and layout == "unaligned":
        pytest.skip("an object array cannot be laid over a byte buffer")
    array = LAYOUTS[layout](links.astype(dtype))
    assert (array == links).all()
    same_or_refused(
        lambda: _add_links_array(array),
        expected,
        f"A {dtype} link array, {layout}, {columns} columns,",
    )


def test_the_usual_link_arrays_are_accepted():
    """So that refusing everything does not pass the test above."""
    for dtype in ("int32", "int64", "uint32", "uint64", "float32", "float64"):
        links = np.array(LINKS)[:, :2].astype(dtype)
        assert same_or_refused(
            lambda links=links: _add_links_array(links), EXPECTED_UNWEIGHTED, dtype
        ), f"a {dtype} link array was refused"
    for dtype in ("float32", "float64"):
        links = np.array(LINKS).astype(dtype)
        assert same_or_refused(
            lambda links=links: _add_links_array(links), EXPECTED, dtype
        ), f"a weighted {dtype} link array was refused"


BAD_ARRAY_ROWS = {
    "fractional source id": ("f8", [1.5, 2, 1.0]),
    "fractional target id": ("f8", [2, 3.9, 1.0]),
    "fractional source id in float32": ("f4", [0.5, 2, 1.0]),
    "negative id in a float array": ("f8", [-1.0, 2, 1.0]),
    "negative id in an integer array": ("i8", [-1, 2, 1]),
    "id just below zero": ("f8", [-0.5, 2, 1.0]),
    "one past the largest id": ("i8", [2**32, 2, 1]),
    "one past the largest id in a float array": ("f8", [2.0**32, 2, 1.0]),
    "nan id": ("f8", [float("nan"), 2, 1.0]),
    "infinite id": ("f8", [float("inf"), 2, 1.0]),
    "negative weight": ("f8", [0, 3, -1.0]),
    "negative weight in an integer array": ("i4", [0, 3, -1]),
    "nan weight": ("f8", [0, 3, float("nan")]),
    "infinite weight": ("f4", [0, 3, float("inf")]),
}


@pytest.mark.parametrize("bad", BAD_ARRAY_ROWS)
def test_a_link_array_with_a_value_that_is_no_link_is_refused(bad):
    dtype, row = BAD_ARRAY_ROWS[bad]
    array = np.array([*UNWEIGHTED, row], dtype=dtype)
    must_refuse(lambda: _add_links_array(array), f"A link array with a {bad}")


# The adapters. Their nodes are labels, so only the weights are values here.


def _networkx(weights, graph_type="DiGraph"):
    nx = pytest.importorskip("networkx")
    graph = getattr(nx, graph_type)()
    graph.add_nodes_from(range(5))
    for (source, target, _), weight in zip(LINKS, weights, strict=True):
        graph.add_edge(source, target, weight=weight)
    return infomap.run(graph, options=OPTIONS)


def _networkx_multigraph(weights):
    return _networkx(weights, "MultiDiGraph")


def _igraph(weights):
    ig = pytest.importorskip("igraph")
    graph = ig.Graph(
        n=5, edges=[(source, target) for source, target, _ in LINKS], directed=True
    )
    graph.es["weight"] = list(weights)
    return infomap.run(graph, options=OPTIONS)


def _edge_index(weights):
    edge_index = np.array([(source, target) for source, target, _ in LINKS]).T
    return Network.from_edge_index(edge_index, edge_weight=weights, directed=True).run(
        options=OPTIONS
    )


def _scipy(weights, fmt="coo"):
    sparse = pytest.importorskip("scipy.sparse")
    rows = [source for source, _, _ in LINKS]
    columns = [target for _, target, _ in LINKS]
    matrix = sparse.coo_matrix((np.asarray(weights), (rows, columns)), shape=(5, 5))
    return Network.from_scipy_sparse_matrix(matrix.asformat(fmt), directed=True).run(
        options=OPTIONS
    )


ADAPTERS = {
    "networkx": _networkx,
    "networkx multigraph": _networkx_multigraph,
    "igraph": _igraph,
    "edge_index": _edge_index,
    "scipy": _scipy,
}

ADAPTER_WEIGHT_TYPES = {
    **WEIGHT_TYPES,
    "numpy.float32 array": lambda weights: np.asarray(weights, dtype="f4"),
    "numpy.float16 array": lambda weights: np.asarray(weights, dtype="f2"),
    "big-endian array": lambda weights: np.asarray(weights, dtype=">f8"),
    "list": list,
}


@pytest.mark.parametrize("adapter", ADAPTERS)
@pytest.mark.parametrize("weight_type", ADAPTER_WEIGHT_TYPES)
def test_an_adapter_reads_every_real_type_as_the_same_weight(adapter, weight_type):
    convert = ADAPTER_WEIGHT_TYPES[weight_type]
    values = [weight for _, _, weight in LINKS]
    if weight_type.endswith("array") or weight_type == "list":
        weights = convert(values)
        if adapter in ("networkx", "networkx multigraph", "igraph"):
            weights = list(weights)
    else:
        weights = [convert(weight) for weight in values]
        if adapter in ("edge_index", "scipy"):
            try:
                weights = np.asarray(weights)
            except REFUSALS:
                return
    same_or_refused(
        lambda: ADAPTERS[adapter](weights),
        EXPECTED,
        f"{weight_type} weights through {adapter}",
    )


def test_the_adapters_accept_plain_weights():
    """So that refusing everything does not pass the test above."""
    values = [weight for _, _, weight in LINKS]
    for adapter, build in ADAPTERS.items():
        assert (
            network_of(
                build(
                    np.asarray(values) if adapter in ("edge_index", "scipy") else values
                )
            )
            == EXPECTED
        ), adapter


@pytest.mark.parametrize("fmt", ["coo", "csr", "csc", "lil", "dok", "bsr", "dia"])
@pytest.mark.parametrize("dtype", ["f4", "f8", ">f8", "i4", "i8", "u1", "longdouble"])
def test_a_sparse_matrix_of_any_format_and_dtype_is_the_same_links(fmt, dtype):
    if np.dtype(dtype).kind in "iu":
        weights = np.ones(len(LINKS), dtype=dtype)
        expected = EXPECTED_UNWEIGHTED
    else:
        weights = np.array([weight for _, _, weight in LINKS], dtype=dtype)
        expected = EXPECTED
    same_or_refused(
        lambda: _scipy(weights, fmt), expected, f"A {dtype} matrix in {fmt} format"
    )


ADAPTER_BAD_WEIGHTS = {
    name: value for name, value in BAD_WEIGHTS.items() if name != "None"
}


@pytest.mark.parametrize("adapter", ADAPTERS)
@pytest.mark.parametrize("bad", ADAPTER_BAD_WEIGHTS)
def test_an_adapter_refuses_a_value_that_is_no_weight(adapter, bad):
    weights = [weight for _, _, weight in LINKS]
    weights[3] = ADAPTER_BAD_WEIGHTS[bad]
    if adapter in ("edge_index", "scipy"):
        try:
            weights = np.asarray(weights)
        except REFUSALS:
            return
    must_refuse(lambda: ADAPTERS[adapter](weights), f"A {bad} weight through {adapter}")


@pytest.mark.parametrize("adapter", ["edge_index", "scipy"])
@pytest.mark.parametrize("dtype", ["c8", "c16"])
def test_an_adapter_refuses_complex_weights(adapter, dtype):
    """Also when every imaginary part is zero: the type cannot hold a weight."""
    for imaginary in (0, 2):
        weights = np.array([weight + imaginary * 1j for _, _, weight in LINKS], dtype)
        must_refuse(
            lambda weights=weights: ADAPTERS[adapter](weights),
            f"{dtype} weights through {adapter}",
        )
