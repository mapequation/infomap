from itertools import groupby
from numbers import Integral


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


def split_optional_weight_rows(
    rows,
    *,
    row_name,
    valid_lengths,
    unpack,
    length_description,
):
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
    def __init__(self, column_count, description, callback):
        self.column_count = column_count
        self.description = description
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

    return RowUnpacker(2, "(source_id, target_id, [weight])", unpack)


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

    return RowUnpacker(4, "(source_node, target_node, [weight])", unpack)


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
    list_method(*sequences)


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


def add_nodes(core, nodes):
    """Add nodes given as ``add_nodes`` takes them, in order."""
    _add_rows(core.addNodes, _node_rows(nodes), num_ids=1)


def _state_node_row(state_id, node_id, name=None, teleportation_weight=None):
    # An unnamed state node and one with an empty name are the same node.
    return state_id, node_id, name or None, teleportation_weight


def add_state_nodes(core, state_nodes):
    """Add state nodes given as ``add_state_nodes`` takes them, in order."""
    rows = state_nodes.items() if hasattr(state_nodes, "items") else state_nodes
    _add_rows(core.addStateNodes, [_state_node_row(*row) for row in rows], num_ids=2)


def _name_row(node_id, name):
    return node_id, "" if name is None else name


def set_names(core, names):
    """Set names given as ``set_names`` takes them."""
    rows = names.items() if hasattr(names, "items") else names
    rows = [_name_row(*row) for row in rows]
    core.addNames([row[0] for row in rows], [row[1] for row in rows])
