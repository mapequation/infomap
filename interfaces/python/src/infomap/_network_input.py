from collections.abc import Mapping
from itertools import groupby
from numbers import Integral, Real
from operator import itemgetter
from typing import Any, NamedTuple

# The engine's node, state and layer ids are unsigned 32-bit ints.
MAX_NODE_ID = 2**32 - 1


class LinkKind(NamedTuple):
    """A kind of link that the engine takes, and how its rows are written."""

    # In the messages to the user
    name: str
    # The engine's function for links as parallel columns. The one for a NumPy
    # matrix has the same name followed by FromNumpy2D.
    add_columns: str
    # The ids of a link, in the order of the columns. A weight may follow them.
    id_names: tuple[str, ...]
    # Whether a row has its ids in two (layer_id, node_id) pairs
    in_pairs: bool = False
    # Whether a matrix of 8-bit or 16-bit numbers is refused
    needs_wide_numbers: bool = False

    @property
    def matrix_format(self):
        return f"({', '.join([*self.id_names, '[weight]'])})"

    @property
    def row_format(self):
        return (
            "(source_node, target_node, [weight])"
            if self.in_pairs
            else self.matrix_format
        )

    @property
    def matrix_widths(self):
        return len(self.id_names), len(self.id_names) + 1

    @property
    def row_lengths(self):
        return (2, 3) if self.in_pairs else self.matrix_widths


LINKS = LinkKind(
    "link", "addLinks", ("source_id", "target_id"), needs_wide_numbers=True
)
MULTILAYER_LINKS = LinkKind(
    "multilayer link",
    "addMultilayerLinks",
    ("source_layer_id", "source_node_id", "target_layer_id", "target_node_id"),
    in_pairs=True,
)
MULTILAYER_INTRA_LINKS = LinkKind(
    "multilayer intra-link",
    "addMultilayerIntraLinks",
    ("layer_id", "source_node_id", "target_node_id"),
)
MULTILAYER_INTER_LINKS = LinkKind(
    "multilayer inter-link",
    "addMultilayerInterLinks",
    ("source_layer_id", "node_id", "target_layer_id"),
)

# Appended to the refusal of a string id on a first-order link: the one input
# where names are welcome is infomap.run(links).
_NAMED_NODES_HINT = (
    " For links between named nodes, pass them to infomap.run(links), which "
    "numbers the names and keeps them on the result; on a builder, number the "
    "nodes yourself and attach the names with set_names()."
)


def _is_refused_id(value):
    """Whether the engine refuses ``value`` as a node, state or layer id."""
    if not isinstance(value, Real):
        return True
    number = float(value)  # nan and inf fail the range test below
    return not (0 <= number <= MAX_NODE_ID and number.is_integer())


def weight_type_error(name, row):
    """The error for a link whose weight, the last value of ``row``, is no number."""
    return TypeError(
        f"{name} weights must be numbers, got {row[-1]!r} in {name} {row!r}. "
        f"Convert the weight column first (float(weight)), and skip a header "
        f"row: it is not a {name}."
    )


def link_type_error(name, id_columns, weights):
    """The readable form of the engine's refusal of a link's ids or weight.

    The bindings report a value they cannot convert as a SWIG overload dump
    (``in method 'Network_addLinks', argument 2 of type
    'std::vector< unsigned int, ...``), which names neither the value nor the
    row. Called after such a ``TypeError`` with the columns that were handed
    over, this finds the first refused value and returns a ``TypeError`` that
    does. Returns ``None`` when every value looks acceptable, so the caller can
    re-raise the original.
    """
    for index, weight in enumerate(weights):
        row = (*(column[index] for column in id_columns), weight)
        if not isinstance(weight, Real):
            return weight_type_error(name, row)
        for column in id_columns:
            value = column[index]
            if not _is_refused_id(value):
                continue
            if isinstance(value, str):
                return TypeError(
                    f"{name} ids must be integers, got the string {value!r} in "
                    f"{name} {row!r}." + (_NAMED_NODES_HINT if name == "link" else "")
                )
            return TypeError(
                f"{name} ids must be integers from 0 to {MAX_NODE_ID}, got "
                f"{value!r} in {name} {row!r}."
            )
    return None


def is_numpy_input(value):
    return value.__class__.__module__.startswith("numpy")


def as_native_contiguous(np, array):
    """Contiguous and in the host's byte order, which the C++ side assumes.

    ``add_links`` hands the raw buffer across with only the dtype's kind and
    itemsize, and ``readUnaligned`` memcpys into a native-endian value -- so a
    big-endian array on a little-endian host was reinterpreted byte-swapped, with
    no exception and no warning. A 6-node, 7-link network read as 1 node and 1
    link with codelength 0. Converting rather than rejecting keeps the values, and
    the array was going to be made contiguous anyway.

    The dtype and the layout are converted in one call on purpose. Swapping first
    with ``astype`` copies twice for an F-ordered input: ``astype`` keeps the
    layout, so the result is still not C-contiguous and ``ascontiguousarray`` then
    copies it again.
    """
    if not array.dtype.isnative:
        return np.ascontiguousarray(array, dtype=array.dtype.newbyteorder("="))
    return np.ascontiguousarray(array)


def as_contiguous_numeric_array(np, array, name):
    if array.dtype.kind not in "uif":
        raise ValueError(f"Numpy {name} arrays must have a numeric dtype.")

    if (array.dtype.kind == "f" and array.dtype.itemsize not in (4, 8)) or (
        array.dtype.kind in "ui" and array.dtype.itemsize not in (1, 2, 4, 8)
    ):
        array = array.astype(np.float64, copy=False)

    return as_native_contiguous(np, array)


def _link_matrix(links, kind):
    import numpy as np

    matrix = np.asarray(links)
    widths = " or ".join(map(str, kind.matrix_widths))
    if matrix.ndim != 2:
        raise ValueError(f"Numpy {kind.name} arrays must be 2D with {widths} columns.")
    if matrix.shape[1] not in kind.matrix_widths:
        raise ValueError(
            f"Numpy {kind.name} arrays must have {widths} columns: {kind.matrix_format}."
        )
    if (
        kind.needs_wide_numbers
        and matrix.dtype.kind in "uif"
        and matrix.dtype.itemsize not in (4, 8)
    ):
        raise ValueError(
            f"Numpy {kind.name} arrays must use 32-bit or 64-bit numeric values."
        )
    return as_contiguous_numeric_array(np, matrix, kind.name)


def _equal_length_columns(rows, valid_lengths):
    """The columns of rows that are plain sequences, all of one valid length.

    ``None`` for any other rows, which have to be read one at a time.
    """
    if not {*map(type, rows)} <= {tuple, list}:
        return None
    lengths = {*map(len, rows)}
    if len(lengths) != 1 or not lengths <= {*valid_lengths}:
        return None
    return [list(map(itemgetter(index), rows)) for index in range(lengths.pop())]


def _ids_of_pairs(pairs):
    try:
        (source_layer_id, source_node_id), (target_layer_id, target_node_id) = pairs
    except (TypeError, ValueError) as err:
        raise ValueError(
            "Each multilayer node must contain 2 values: (layer_id, node_id)."
        ) from err
    return source_layer_id, source_node_id, target_layer_id, target_node_id


def link_columns(links, kind):
    """The rows of ``links`` as one list for each id, and one of the weights."""
    if not kind.in_pairs and isinstance(links, (list, tuple)):
        columns = _equal_length_columns(links, kind.row_lengths)
        if columns is not None:
            if len(columns) == len(kind.id_names):
                columns.append([1.0] * len(links))
            return tuple(columns)

    columns = [[] for _ in kind.id_names]
    weights = []
    row_lengths = kind.row_lengths
    lengths = " or ".join(map(str, row_lengths)) + " values"

    for link in links:
        try:
            length = len(link)
        except TypeError as err:
            raise ValueError(
                f"Each {kind.name} must be a sequence of {lengths}."
            ) from err

        if length not in row_lengths:
            raise ValueError(
                f"Each {kind.name} must contain {lengths}: {kind.row_format}."
            )

        if length == row_lengths[0]:
            ids, weight = link, 1.0
        else:
            *ids, weight = link
        if kind.in_pairs:
            ids = _ids_of_pairs(ids)
        for column, value in zip(columns, ids, strict=True):
            column.append(value)
        weights.append(weight)

    return (*columns, weights)


def add_link(network, source_id, target_id, weight):
    """Add one link."""
    try:
        network.addLink(source_id, target_id, weight)
    except (TypeError, OverflowError):
        explained = link_type_error("link", ((source_id,), (target_id,)), (weight,))
        if explained is None:
            raise
        raise explained from None


def add_link_columns(network, *columns, kind=LINKS):
    """Add links given as parallel columns, the weights last, in one engine call."""
    try:
        getattr(network, kind.add_columns)(*columns)
    except TypeError:
        explained = link_type_error(kind.name, columns[:-1], columns[-1])
        if explained is None:
            raise
        raise explained from None


def add_links(network, links, kind):
    """Add links given as rows or as a NumPy matrix, in order.

    The engine takes them all in one call, and reads a matrix itself.
    """
    if not is_numpy_input(links):
        add_link_columns(network, *link_columns(links, kind), kind=kind)
        return
    matrix = _link_matrix(links, kind)
    getattr(network, f"{kind.add_columns}FromNumpy2D")(
        matrix, *matrix.shape, matrix.dtype.kind, matrix.dtype.itemsize
    )


class IntraInterLinks:
    """Multilayer links collected as columns, for two engine calls in all.

    The engine keeps the links within the layers apart from the links between
    them, so handing over each kind on its own gives the network that adding
    them one by one does.
    """

    def __init__(self):
        self._intra = ([], [], [], [])
        self._inter = ([], [], [], [])

    def add(self, source, target, weight):
        """Add a link between two ``(layer_id, node_id)`` pairs."""
        source_layer_id, source_node_id = source
        target_layer_id, target_node_id = target
        if source_layer_id == target_layer_id:
            row = (source_layer_id, source_node_id, target_node_id, weight)
            columns = self._intra
        elif source_node_id == target_node_id:
            row = (source_layer_id, source_node_id, target_layer_id, weight)
            columns = self._inter
        else:
            raise ValueError(
                "Multilayer intra/inter format does not support 'diagonal' links. "
                "Use `multilayer_inter_intra_format=False`"
            )
        for column, value in zip(columns, row, strict=True):
            column.append(value)

    def add_to(self, network):
        if self._intra[0]:
            add_link_columns(network, *self._intra, kind=MULTILAYER_INTRA_LINKS)
        if self._inter[0]:
            add_link_columns(network, *self._inter, kind=MULTILAYER_INTER_LINKS)


def partition_to_internal_ids(initial_partition: Any, id_to_label: Any) -> Any:
    """Translate a graph-label-keyed ``initial_partition`` to internal node ids.

    ``run()`` on a graph adapter keys its ``Result`` by internal node id, but the
    natural mental model -- and :func:`infomap.find_communities` -- keys the
    initial partition by the graph's own node labels. Map labels back to ids so
    both take ``{label: module}``. Keys not found in the label map pass through
    unchanged, so an already-id-keyed partition and an integer-labeled graph
    (where id == label) are both no-ops.
    """
    if not isinstance(initial_partition, Mapping) or not id_to_label:
        return initial_partition
    label_to_id = {label: node_id for node_id, label in id_to_label.items()}
    return {
        label_to_id.get(key, key): module_id
        for key, module_id in initial_partition.items()
    }


# Node input. Each public node method (Infomap's and Network's) reads its input
# into rows here and hands the engine whole columns, one call per batch instead
# of one per node.


def _node_row(node_id, name=None, teleportation_weight=None):
    """The arguments of one ``add_node`` call as a row.

    An empty name, like ``None``, leaves the node's name unset, and a weight of
    ``None`` leaves its weight unset.
    """
    if name is not None and not len(name):
        name = None
    return node_id, name, teleportation_weight


def _node_rows(nodes):
    if hasattr(nodes, "items"):
        return [
            _node_row(node, attr) if isinstance(attr, str) else _node_row(node, *attr)
            for node, attr in nodes.items()
        ]
    return [
        _node_row(int(node)) if isinstance(node, Integral) else _node_row(*node)
        for node in nodes
    ]


def _add_rows(add, rows, num_ids):
    """Add rows in order through the engine's batch overloads.

    A row is its ``num_ids`` ids followed by optional values, ``None`` where
    not given. Each overload takes only the columns it sets, with one value per
    row, so the rows go in one call per run of consecutive rows that give the
    same values. Usual input gives the same values throughout: one call.
    """
    for given, run in groupby(
        rows, key=lambda row: tuple(value is not None for value in row[num_ids:])
    ):
        columns = list(zip(*run, strict=True))
        optional = (
            column for column, has in zip(columns[num_ids:], given, strict=True) if has
        )
        add(*columns[:num_ids], *optional)


def add_nodes(network, nodes):
    """Add nodes given as ``add_nodes`` takes them, in order."""
    if isinstance(nodes, range):
        network.addNodes(list(nodes))
        return
    _add_rows(network.addNodes, _node_rows(nodes), num_ids=1)


def _state_node_row(state_id, node_id, name=None, teleportation_weight=None):
    # An unnamed state node and one with an empty name are the same node.
    return state_id, node_id, name or None, teleportation_weight


def add_state_nodes(network, state_nodes):
    """Add state nodes given as ``add_state_nodes`` takes them, in order."""
    rows = state_nodes.items() if hasattr(state_nodes, "items") else state_nodes
    _add_rows(network.addStateNodes, [_state_node_row(*row) for row in rows], num_ids=2)


def _name_row(node_id, name):
    return node_id, "" if name is None else name


def set_names(network, names):
    """Set names given as ``set_names`` takes them."""
    rows = names.items() if hasattr(names, "items") else names
    rows = [_name_row(*row) for row in rows]
    network.addNames([row[0] for row in rows], [row[1] for row in rows])


def set_meta_data(network, node_id, meta_category):
    """Set the meta data of a node, or of each node in a mapping."""
    if meta_category is None and hasattr(node_id, "items"):
        for node, category in node_id.items():
            network.addMetaData(node, category)
    else:
        network.addMetaData(node_id, meta_category)
