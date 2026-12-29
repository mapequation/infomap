from collections.abc import Mapping
from itertools import groupby
from numbers import Integral, Real
from operator import itemgetter
from typing import Any

# The engine's node, state and layer ids are unsigned 32-bit ints.
MAX_NODE_ID = 2**32 - 1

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

    ``add_bulk_links`` hands the raw buffer across with only the dtype's kind and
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


def normalize_numpy_links(
    links,
    *,
    name,
    valid_columns,
    column_description,
    require_32_or_64_bit=False,
):
    import numpy as np

    links_array = np.asarray(links)
    columns = " or ".join(str(column) for column in valid_columns)
    if links_array.ndim != 2:
        raise ValueError(f"Numpy {name} arrays must be 2D with {columns} columns.")
    if links_array.shape[1] not in valid_columns:
        raise ValueError(
            f"Numpy {name} arrays must have {columns} columns: {column_description}."
        )

    if require_32_or_64_bit:
        if links_array.dtype.kind not in "uif":
            raise ValueError(f"Numpy {name} arrays must have a numeric dtype.")
        if links_array.dtype.itemsize not in (4, 8):
            raise ValueError(
                f"Numpy {name} arrays must use 32-bit or 64-bit numeric values."
            )
        return as_native_contiguous(np, links_array)

    return as_contiguous_numeric_array(np, links_array, name)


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


def split_optional_weight_rows(
    rows,
    *,
    row_name,
    valid_lengths,
    unpack,
    length_description,
):
    if unpack.flat and isinstance(rows, (list, tuple)):
        columns = _equal_length_columns(rows, valid_lengths)
        if columns is not None:
            if len(columns) == unpack.column_count:
                columns.append([1.0] * len(rows))
            return tuple(columns)

    columns = [[] for _ in range(unpack.column_count)]
    weights = []

    for row in rows:
        try:
            row_length = len(row)
        except TypeError as err:
            raise ValueError(
                f"Each {row_name} must be a sequence of {length_description}."
            ) from err

        if row_length not in valid_lengths:
            raise ValueError(
                f"Each {row_name} must contain {length_description}: {unpack.description}."
            )

        values, weight = unpack(row, row_length)
        for column, value in zip(columns, values, strict=True):
            column.append(value)
        weights.append(weight)

    return (*columns, weights)


class RowUnpacker:
    def __init__(self, column_count, description, callback, *, flat):
        self.column_count = column_count
        self.description = description
        # Whether a row holds the columns in order, with the weight last.
        self.flat = flat
        self._callback = callback

    def __call__(self, row, row_length):
        return self._callback(row, row_length)


def first_order_unpacker():
    def unpack(row, row_length):
        if row_length == 2:
            source_id, target_id = row
            return (source_id, target_id), 1.0
        source_id, target_id, weight = row
        return (source_id, target_id), weight

    return RowUnpacker(2, "(source_id, target_id, [weight])", unpack, flat=True)


def flat_multilayer_unpacker(value_names):
    def unpack(row, row_length):
        if row_length == len(value_names):
            return tuple(row), 1.0
        *values, weight = row
        return tuple(values), weight

    return RowUnpacker(
        len(value_names),
        f"({', '.join([*value_names, '[weight]'])})",
        unpack,
        flat=True,
    )


def paired_multilayer_unpacker():
    def unpack(row, row_length):
        if row_length == 2:
            source_node, target_node = row
            weight = 1.0
        else:
            source_node, target_node, weight = row

        try:
            source_layer_id, source_node_id = source_node
            target_layer_id, target_node_id = target_node
        except (TypeError, ValueError) as err:
            raise ValueError(
                "Each multilayer node must contain 2 values: (layer_id, node_id)."
            ) from err

        return (
            source_layer_id,
            source_node_id,
            target_layer_id,
            target_node_id,
        ), weight

    return RowUnpacker(4, "(source_node, target_node, [weight])", unpack, flat=False)


def add_bulk_links(
    links,
    *,
    numpy_method,
    list_method,
    name,
    valid_columns,
    column_description,
    valid_lengths,
    unpack,
    length_description,
    require_32_or_64_bit=False,
):
    """Route a links input to the right C++ bulk constructor.

    NumPy input goes to ``numpy_method`` (an ``addXFromNumpy2D`` SWIG bound
    method); any other iterable is normalized once and handed as parallel
    sequences to ``list_method`` (an ``addX`` SWIG bound method). The hot path
    stays in C++; no per-element Python loop is introduced. Shared by the
    single-layer and multilayer bulk builders.
    """
    if is_numpy_input(links):
        links_array = normalize_numpy_links(
            links,
            name=name,
            valid_columns=valid_columns,
            column_description=column_description,
            require_32_or_64_bit=require_32_or_64_bit,
        )
        numpy_method(
            links_array,
            links_array.shape[0],
            links_array.shape[1],
            links_array.dtype.kind,
            links_array.dtype.itemsize,
        )
        return

    sequences = split_optional_weight_rows(
        links,
        row_name=name,
        valid_lengths=valid_lengths,
        unpack=unpack,
        length_description=length_description,
    )
    try:
        list_method(*sequences)
    except TypeError:
        explained = link_type_error(name, sequences[:-1], sequences[-1])
        if explained is None:
            raise
        raise explained from None


def _add_columns(add, name, id_columns, weights):
    try:
        add(*id_columns, weights)
    except TypeError:
        explained = link_type_error(name, id_columns, weights)
        if explained is None:
            raise
        raise explained from None


def add_link_columns(network, sources, targets, weights):
    """Add links given as parallel columns, in order, in one engine call."""
    _add_columns(network.addLinks, "link", (sources, targets), weights)


class IntraInterLinks:
    """Multilayer links collected as columns, for two engine calls in all.

    The engine keeps the links within the layers apart from the links between
    them, so handing over each kind on its own gives the network that adding
    them one by one does.
    """

    def __init__(self):
        self._intra = ([], [], [])
        self._intra_weights = []
        self._inter = ([], [], [])
        self._inter_weights = []

    def add(self, source, target, weight):
        """Add a link between two ``(layer_id, node_id)`` pairs."""
        source_layer_id, source_node_id = source
        target_layer_id, target_node_id = target
        if source_layer_id == target_layer_id:
            row = (source_layer_id, source_node_id, target_node_id)
            columns, weights = self._intra, self._intra_weights
        elif source_node_id == target_node_id:
            row = (source_layer_id, source_node_id, target_layer_id)
            columns, weights = self._inter, self._inter_weights
        else:
            raise ValueError(
                "Multilayer intra/inter format does not support 'diagonal' links. "
                "Use `multilayer_inter_intra_format=False`"
            )
        for column, value in zip(columns, row, strict=True):
            column.append(value)
        weights.append(weight)

    def add_to(self, network):
        if self._intra_weights:
            _add_columns(
                network.addMultilayerIntraLinks,
                "multilayer intra-link",
                self._intra,
                self._intra_weights,
            )
        if self._inter_weights:
            _add_columns(
                network.addMultilayerInterLinks,
                "multilayer inter-link",
                self._inter,
                self._inter_weights,
            )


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
