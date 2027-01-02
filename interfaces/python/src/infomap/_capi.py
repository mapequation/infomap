"""The engine through its C interface (``interfaces/c/infomap.h``), with ctypes.

It has the names of ``_swig.py``, so that ``_bindings.py`` can use either. The
library is the one that ``INFOMAP_C_LIBRARY`` names, or the one beside this file.
"""

from __future__ import annotations

import ctypes as C
import os
import sys
from array import array
from itertools import accumulate
from pathlib import Path


class _Column(C.Structure):
    _fields_ = [
        ("name", C.c_char_p),
        ("type", C.c_char),
        ("data", C.c_void_p),
        ("size", C.c_size_t),
        ("stride", C.c_size_t),
    ]


_Emit = C.CFUNCTYPE(None, C.c_void_p, C.POINTER(_Column))
_Interrupt = C.CFUNCTYPE(C.c_int, C.c_void_p)
_Log = C.CFUNCTYPE(None, C.c_uint, C.c_char_p)

_SUFFIX = {"win32": ".dll", "darwin": ".dylib"}.get(sys.platform, ".so")
# PyDLL keeps the lock of the interpreter during a call, which _poll needs
_lib = C.PyDLL(
    os.environ.get("INFOMAP_C_LIBRARY")
    or str(Path(__file__).with_name("libinfomap" + _SUFFIX))
)
_ANSWER = [_Emit, C.c_void_p]
_TABLE = [C.c_void_p, C.c_char_p, C.POINTER(_Column), C.c_size_t, *_ANSWER]
for _name, _result, _arguments in (
    ("infomap_new_network", C.c_void_p, [C.c_char_p, *_ANSWER]),
    ("infomap_new_engine", C.c_void_p, [C.c_char_p, C.c_void_p, *_ANSWER]),
    ("infomap_free", None, [C.c_void_p]),
    ("infomap_put", C.c_int, _TABLE),
    ("infomap_get", C.c_int, _TABLE),
    ("infomap_add_link", C.c_int, [C.c_void_p, C.c_double, C.c_double, C.c_double]),
    ("infomap_run", C.c_int, [C.c_void_p, C.c_char_p, _Interrupt, *_ANSWER]),
    ("infomap_main", C.c_int, [C.c_char_p, _Interrupt, *_ANSWER]),
    ("infomap_set_log", None, [_Log]),
):
    getattr(_lib, _name).restype = _result
    getattr(_lib, _name).argtypes = _arguments

# Runs the handlers of pending signals, and what they raise is raised when the run has
# stopped. It is asked on the thread that called, which has the lock of the interpreter.
_poll = C.cast(C.pythonapi.PyErr_CheckSignals, _Interrupt)


class _Answer(dict):
    """The columns of an answer by their name: an array each, or a list of str."""

    def __init__(self):
        super().__init__()
        self.emit = _Emit(self._take)

    def _take(self, _, column):
        column = column.contents
        kind = column.type.decode()
        if kind == "s":
            text = C.string_at(column.data, column.size)
            values = text.decode("utf-8", "surrogateescape").split("\0")[:-1]
        else:
            values = array("b" if kind == "?" else kind)
            if column.size:
                values.frombytes(
                    C.string_at(column.data, column.size * values.itemsize)
                )
        self[column.name.decode()] = values

    def check(self):
        if "error" in self:
            raise RuntimeError(self["error"][0])

    def one(self, name):
        return self[name][0]


def _index(value):
    """An id from a value that array() refused: a number without a fraction."""
    number = None if isinstance(value, (str, bytes)) else int(value)
    if number != value or not 0 <= number < 2**32:
        raise TypeError(f"an id must be an integer from 0 to 4294967295, not {value!r}")
    return number


def _number(value):
    if isinstance(value, (str, bytes)):
        raise TypeError(f"a weight must be a number, not {value!r}")
    return float(value)


def _numeric(typecode, values, convert):
    if isinstance(values, (str, bytes)):
        raise TypeError(f"a column must be a sequence of numbers, not {values!r}")
    values = values if isinstance(values, (list, tuple, array)) else list(values)
    try:
        return array(typecode, values)
    except (TypeError, OverflowError):
        pass
    try:
        return array(typecode, map(convert, values))
    except (ValueError, OverflowError) as error:
        raise TypeError(str(error)) from None


def ids(values):
    """A column of ids."""
    return _numeric("I", values, _index)


def numbers(values):
    """A column of weights."""
    return _numeric("d", values, _number)


def _text(value):
    return value.encode("utf-8", "surrogateescape")


def _columns(columns):
    """The columns as the C interface takes them, with what has to be kept meanwhile."""
    kept = []
    given = (_Column * len(columns))()
    for column, (name, values) in zip(given, columns.items(), strict=True):
        if isinstance(
            values, tuple
        ):  # A column of a matrix: type, address, size, stride
            kind, address, size, stride = values
        elif isinstance(values, array):
            address, size = values.buffer_info()
            kind, stride = values.typecode, 0
        else:  # A str, or a list of them
            texts = [values] if isinstance(values, str) else values
            text = b"".join(_text(value) + b"\0" for value in texts)
            values = C.create_string_buffer(text, len(text))
            kind, address, size, stride = "s", C.addressof(values), len(text), 0
        kept.append(values)
        column.name = name.encode()
        column.type = kind.encode()
        column.data = address
        column.size = size
        column.stride = stride
    return given, kept


def _scalar(value):
    return array("d", (value,))


class _Handle:
    _handle = None

    def _put(self, table, **columns):
        answer = _Answer()
        given, _kept = _columns(columns)
        _lib.infomap_put(
            self._handle, table.encode(), given, len(given), answer.emit, None
        )
        answer.check()
        return answer

    def _get(self, table, **columns):
        answer = _Answer()
        given, _kept = _columns(
            {
                k: v if isinstance(v, (str, array)) else _scalar(v)
                for k, v in columns.items()
            }
        )
        _lib.infomap_get(
            self._handle, table.encode(), given, len(given), answer.emit, None
        )
        answer.check()
        return answer

    def __del__(self):
        if self._handle:
            _lib.infomap_free(self._handle)
            self._handle = None


_add_link = _lib.infomap_add_link

# struct codes of the kinds and sizes that NumPy gives
_NUMPY_TYPES = {
    ("f", 8): "d", ("f", 4): "f",
    ("i", 8): "q", ("i", 4): "i", ("i", 2): "h", ("i", 1): "b",
    ("u", 8): "Q", ("u", 4): "I", ("u", 2): "H", ("u", 1): "B",
}  # fmt: skip


class Network(_Handle):
    def __init__(self, flags):
        answer = _Answer()
        self._handle = _lib.infomap_new_network(_text(flags), answer.emit, None)
        answer.check()

    def numNodes(self):
        return self._get("status").one("num_nodes")

    def numPhysicalNodes(self):
        return self._get("status").one("num_physical_nodes")

    def numLinks(self):
        return self._get("status").one("num_links")

    def bipartiteStartId(self):
        return self._get("status").one("bipartite_start_id")

    def flowModelIsSet(self):
        return bool(self._get("status").one("flow_model_is_set"))

    def haveLinksThatAreLeftOutBy(self, weightThreshold, noSelfLinks):
        answer = self._get(
            "have_links_left_out",
            weight_threshold=weightThreshold,
            no_self_links=noSelfLinks,
        )
        return bool(answer.one("have_links_left_out"))

    def readInputData(self, filename, accumulate):
        self._put("file", filename=filename, accumulate=_scalar(accumulate))

    def addMetaData(self, nodeId, meta):
        self._put("meta_data", node_id=ids((nodeId,)), meta_data=array("i", (meta,)))

    def setBipartiteStartId(self, startId):
        self._put("bipartite_start_id", node_id=ids((startId,)))

    def addLink(self, sourceId, targetId, weight):
        try:
            if _add_link(self._handle, sourceId, targetId, weight) == 0:
                return
        except C.ArgumentError:
            pass
        self.addLinks((sourceId,), (targetId,), (weight,))  # It says what is wrong

    def removeLink(self, sourceId, targetId):
        answer = self._put(
            "removed_links", source_id=ids((sourceId,)), target_id=ids((targetId,))
        )
        return bool(answer.one("removed"))

    def addMultilayerIntraLink(self, layer, n1, n2, weight):
        self.addMultilayerIntraLinks((layer,), (n1,), (n2,), (weight,))

    def addMultilayerLink(self, layer1, n1, layer2, n2, weight):
        self.addMultilayerLinks((layer1,), (n1,), (layer2,), (n2,), (weight,))

    def addMultilayerInterLink(self, layer1, n, layer2, interWeight):
        self.addMultilayerInterLinks((layer1,), (n,), (layer2,), (interWeight,))

    def addNodes(self, nodeIds, *names_and_weights):
        self._put("nodes", node_id=ids(nodeIds), **self._optional(names_and_weights))

    def addStateNodes(self, stateIds, nodeIds, *names_and_weights):
        self._put(
            "state_nodes",
            state_id=ids(stateIds),
            node_id=ids(nodeIds),
            **self._optional(names_and_weights),
        )

    @staticmethod
    def _optional(names_and_weights):
        columns = {}
        for values in names_and_weights:
            is_text = len(values) > 0 and isinstance(values[0], str)
            columns["name" if is_text else "weight"] = (
                list(values) if is_text else numbers(values)
            )
        return columns

    def addNames(self, nodeIds, names):
        self._put("names", node_id=ids(nodeIds), name=list(names))

    def addLinks(self, sourceIds, targetIds, weights):
        self._put(
            "links",
            source_id=ids(sourceIds),
            target_id=ids(targetIds),
            weight=numbers(weights),
        )

    def addMultilayerLinks(
        self, sourceLayerIds, sourceNodeIds, targetLayerIds, targetNodeIds, weights
    ):
        self._put(
            "multilayer_links",
            source_layer_id=ids(sourceLayerIds),
            source_node_id=ids(sourceNodeIds),
            target_layer_id=ids(targetLayerIds),
            target_node_id=ids(targetNodeIds),
            weight=numbers(weights),
        )

    def addMultilayerIntraLinks(self, layerIds, sourceNodeIds, targetNodeIds, weights):
        self._put(
            "intra_links",
            layer_id=ids(layerIds),
            source_node_id=ids(sourceNodeIds),
            target_node_id=ids(targetNodeIds),
            weight=numbers(weights),
        )

    def addMultilayerInterLinks(self, sourceLayerIds, nodeIds, targetLayerIds, weights):
        self._put(
            "inter_links",
            source_layer_id=ids(sourceLayerIds),
            node_id=ids(nodeIds),
            target_layer_id=ids(targetLayerIds),
            weight=numbers(weights),
        )

    def addMultilayerNodes(self, stateIds, layerIds, nodeIds, weights):
        self._put(
            "multilayer_nodes",
            state_id=ids(stateIds),
            layer_id=ids(layerIds),
            node_id=ids(nodeIds),
            weight=numbers(weights),
        )

    def _put_matrix(self, table, names, links, shape):
        num_rows, num_columns, kind, item_size = shape
        if num_columns not in (len(names), len(names) + 1):
            raise RuntimeError(
                f"NumPy link arrays must have {len(names)} or {len(names) + 1} columns"
            )
        code = _NUMPY_TYPES.get((kind, item_size))
        if code is None:
            raise RuntimeError("Unsupported NumPy dtype for links")
        address = links.__array_interface__["data"][0]
        self._put(
            table,
            **{
                name: (code, address + i * item_size, num_rows, num_columns * item_size)
                for i, name in enumerate([*names, "weight"][:num_columns])
            },
        )

    def addLinksFromNumpy2D(self, links, *shape):
        self._put_matrix("links", ("source_id", "target_id"), links, shape)

    def addMultilayerLinksFromNumpy2D(self, links, *shape):
        names = (
            "source_layer_id",
            "source_node_id",
            "target_layer_id",
            "target_node_id",
        )
        self._put_matrix("multilayer_links", names, links, shape)

    def addMultilayerIntraLinksFromNumpy2D(self, links, *shape):
        names = ("layer_id", "source_node_id", "target_node_id")
        self._put_matrix("intra_links", names, links, shape)

    def addMultilayerInterLinksFromNumpy2D(self, links, *shape):
        names = ("source_layer_id", "node_id", "target_layer_id")
        self._put_matrix("inter_links", names, links, shape)

    def add_multilayer_node(self, state_id, layer_id, node_id, weight=1.0, name=None):
        """Add a multilayer node with a given state id, and return that id. A state node
        that already exists keeps its name."""
        answer = self._put(
            "multilayer_nodes",
            state_id=ids((state_id,)),
            layer_id=ids((layer_id,)),
            node_id=ids((node_id,)),
            weight=numbers((weight,)),
            name=name or "",
        )
        return answer.one("state_id")

    def add_multilayer_state_link(
        self, source_state_id, source_layer_id, source_node_id,
        target_state_id, target_layer_id, target_node_id, weight=1.0,
    ):  # fmt: skip
        """Add a link between two multilayer nodes with given state ids."""
        self._put(
            "multilayer_links",
            source_state_id=ids((source_state_id,)),
            source_layer_id=ids((source_layer_id,)),
            source_node_id=ids((source_node_id,)),
            target_state_id=ids((target_state_id,)),
            target_layer_id=ids((target_layer_id,)),
            target_node_id=ids((target_node_id,)),
            weight=numbers((weight,)),
        )


class FlowData:
    """The flow of a node, as its ``data``."""

    def __init__(self, table, row):
        self.flow = table["flow"][row]
        self.enter_flow = table["enter_flow"][row]
        self.exit_flow = table["exit_flow"][row]
        self.teleport_flow = table["teleport_flow"][row]
        self.teleport_weight = table["teleport_weight"][row]


def _field(name, doc, convert=None):
    def get(self):
        value = self._table[name][self._row]
        return value if convert is None else convert(value)

    return property(get, doc=doc)


class InfoNode:
    """A node in the hierarchical partition tree.

    The underlying node type of the tree-walking iterators on :class:`Infomap`
    (:meth:`Infomap.tree`, :meth:`Infomap.nodes`, and friends); the iterators
    proxy its attributes and expose it directly via their ``current()`` method.
    Exposes the node's ids, flow, and position in the tree as properties."""

    def __init__(self, table, row):
        self._table = table
        self._row = row

    state_id = _field("state_id", "The state id of the node.")
    node_id = _field("node_id", "The physical node id.")
    layer_id = _field("layer_id", "The layer id of a multilayer node.")
    flow = _field("flow", "The flow of the node.")
    child_degree = _field("child_degree", "The number of children.")
    is_leaf = _field(
        "child_degree", "True if the node has no children.", lambda n: n == 0
    )
    is_leaf_module = _field(
        "is_leaf_module", "True if the node has children but no grandchildren.", bool
    )
    is_root = _field("is_root", "True if the node has no parent.", bool)

    @property
    def data(self):
        return FlowData(self._table, self._row)

    @property
    def meta_data(self):
        """Meta data (on first dimension if more)."""
        return self.get_meta_data()

    def get_meta_data(self, dimension=0):
        """Get meta data on a specific dimension.

        Parameters
        ----------
        dimension : int
            The dimension (default 0)

        Returns
        -------
        int
            The meta data
        """
        column = self._table.get(f"meta_data_{dimension}")
        return 0 if column is None else int(column[self._row])

    @property
    def state_nodes(self):
        """The ids of the state nodes that a leaf of :meth:`Infomap.physical_tree` stands
        for, a tuple of ints. Empty on other nodes."""
        return self._table.part("state_nodes_flat", "num_state_nodes", self._row)


class _Walk(dict):
    """The rows of a walk over the tree, with the parts of the ragged columns."""

    def part(self, flat, sizes, row):
        ends = self.get(sizes + "_ends")
        if ends is None:
            ends = self[sizes + "_ends"] = array(
                "Q", accumulate(self[sizes], initial=0)
            )
        return tuple(self[flat][ends[row] : ends[row + 1]])


class InfomapIterator:
    """Depth-first pre-order iterator over the full partition tree, modules and
    leaf nodes alike. Returned by :meth:`Infomap.tree`. Each step exposes the
    current node's attributes (``module_id``, ``path``, ``depth``, ``flow``, ...)
    directly on the iterator."""

    def __init__(self, table, row=0):
        self._table = table
        self._row = row
        self._firstYielded = False

    module_id = _field("module_id", "The module id of the node.")
    depth = _field("depth", "The depth of the node in the tree.")
    child_index = _field("child_index", "The child index of the node.")
    modular_centrality = _field(
        "modular_centrality", "The modular centrality of the node."
    )

    @property
    def path(self):
        """The path to the node in the tree, a tuple of ints."""
        return self._table.part("path_flat", "depth", self._row)

    def current(self):
        return None if self.isEnd() else InfoNode(self._table, self._row)

    def stepForward(self):
        if not self.isEnd():
            self._row += 1

    def copy(self):
        return type(self)(self._table, self._row)

    def isEnd(self):
        return self._row >= len(self._table["depth"])

    def __iter__(self):
        return self

    def __next__(self):
        if self._firstYielded:
            self.stepForward()
        self._firstYielded = True
        if self.isEnd():
            raise StopIteration
        return self.copy()

    def __getattr__(self, name):
        # Forward to the node it currently points to
        if name.startswith("__") or name in ("_table", "_row"):
            raise AttributeError(name)
        return getattr(self.current(), name)


class InfomapLeafModuleIterator(InfomapIterator):
    """Iterator over the leaf modules of the partition tree (modules whose children
    are leaf nodes). Returned by :meth:`Infomap.leaf_modules`."""


class InfomapLeafIterator(InfomapIterator):
    """Iterator over the leaf nodes of the partition tree. Returned by
    :meth:`Infomap.nodes`."""


class InfomapIteratorPhysical(InfomapIterator):
    """Like :class:`InfomapIterator`, but aggregates state nodes belonging to the
    same physical node within each leaf module. Returned by
    :meth:`Infomap.physical_tree` for memory networks."""


class InfomapLeafIteratorPhysical(InfomapIteratorPhysical):
    """Iterator over the leaf nodes of the partition tree, aggregating state nodes
    belonging to the same physical node within each leaf module."""


def _array_arguments(columns):
    # As the SWIG binding gives them
    return {name: (values.typecode, values) for name, values in columns.items()}


_SUMMARY_FLAGS = ("have_memory", "directed", "flow_converged")


class InfomapWrapper(_Handle):
    def __init__(self, flags, network):
        answer = _Answer()
        self._network = network  # It has to outlive the engine
        self._handle = _lib.infomap_new_engine(
            _text(flags), network._handle, answer.emit, None
        )
        answer.check()

    def network(self):
        return self._network

    def setInitialPartition(self, nodeIds, moduleIds):
        self._put("initial_partition", node_id=ids(nodeIds), module_id=ids(moduleIds))

    def setMultilayerInitialPartition(self, layerIds, nodeIds, moduleIds):
        self._put(
            "initial_partition",
            layer_id=ids(layerIds),
            node_id=ids(nodeIds),
            module_id=ids(moduleIds),
        )

    def _setClusterDataIsHard(self, value):
        self._put("cluster_data_is_hard", value=_scalar(value))

    def run(self, parameters):
        answer = _Answer()
        _lib.infomap_run(self._handle, _text(parameters), _poll, answer.emit, None)
        answer.check()

    def nodeColumns(self, level, states):
        return _array_arguments(self._get("nodes", level=level, states=states))

    def linkColumns(self, flow):
        return _array_arguments(self._get("links", flow=flow))

    def getSummary(self):
        answer = self._get("summary")
        summary = {"codelengths": tuple(answer.pop("codelengths"))}
        for name in answer:
            value = answer.one(name)
            summary[name] = bool(value) if name in _SUMMARY_FLAGS else value
        return summary

    def codelengths(self):
        return tuple(self._get("status")["codelengths"])

    def getEntropyRate(self):
        return self._get("entropy_rate").one("entropy_rate")

    def getMetaCodelength(self, unweighted=False):
        return self._get("status").one(
            "meta_entropy" if unweighted else "meta_codelength"
        )

    def getEffectiveNumModules(self, level):
        return self._get("effective_num_modules", level=level).one(
            "effective_num_modules"
        )

    def provenanceJson(self):
        return self._get("provenance")["json"][0]

    def getName(self, id):
        return self._get("name", id=ids((id,)))["name"][0]

    def getNames(self):
        answer = self._get("names")
        return dict(zip(answer["id"], answer["name"], strict=True))

    def getStateNames(self):
        answer = self._get("state_names")
        return dict(zip(answer["id"], answer["name"], strict=True))

    def getModules(self, level, states):
        answer = self._get("modules", level=level, states=states)
        return dict(zip(answer["id"], answer["module_id"], strict=True))

    def getMultilevelModules(self, states):
        answer = self._get("multilevel_modules", states=states)
        modules, start = {}, 0
        for id, size in zip(answer["id"], answer["num_levels"], strict=True):
            modules[id] = tuple(answer["module_ids_flat"][start : start + size])
            start += size
        return modules

    def _walk(self, of, level, physical=False):
        return _Walk(self._get("tree", of=of, level=level, physical=physical))

    def iterTree(self, level):
        return InfomapIterator(self._walk("all", level))

    def iterTreePhysical(self, level):
        return InfomapIteratorPhysical(self._walk("all", level, True))

    def iterLeafModules(self, level=1):
        return InfomapLeafModuleIterator(self._walk("leaf_modules", level))

    def iterLeafNodes(self, level):
        return InfomapLeafIterator(self._walk("leaf_nodes", level))

    def iterLeafNodesPhysical(self, level):
        return InfomapLeafIteratorPhysical(self._walk("leaf_nodes", level, True))

    def _write(self, format, filename, **arguments):
        return self._get("file", format=format, filename=filename, **arguments)[
            "filename"
        ][0]

    def writeTree(self, filename, states):
        return self._write("tree", filename, states=states)

    def writeFlowTree(self, filename, states):
        return self._write("ftree", filename, states=states)

    def writeNewickTree(self, filename, states):
        return self._write("newick", filename, states=states)

    def writeJsonTree(self, filename, states):
        return self._write("json", filename, states=states)

    def writeCsvTree(self, filename, states):
        return self._write("csv", filename, states=states)

    def writeClu(self, filename, states, moduleIndexLevel):
        return self._write("clu", filename, states=states, level=moduleIndexLevel)

    def writeStateNetwork(self, filename):
        self._write("states", filename)

    def writePajekNetwork(self, filename, printFlow):
        self._write("network", filename, flow=printFlow)


def _status_number(method, name, convert=None):
    def get(self):
        value = self._get("status").one(name)
        return value if convert is None else convert(value)

    get.__name__ = method
    setattr(InfomapWrapper, method, get)


for _method, _column, _convert in (
    ("codelength", "codelength", None),
    ("getIndexCodelength", "index_codelength", None),
    ("getModuleCodelength", "module_codelength", None),
    ("getOneLevelCodelength", "one_level_codelength", None),
    ("getRelativeCodelengthSavings", "relative_codelength_savings", None),
    ("elapsedTime", "elapsed_time", None),
    ("maxTreeDepth", "num_levels", None),
    ("numTopModules", "num_top_modules", None),
    ("numNonTrivialTopModules", "num_non_trivial_top_modules", None),
    ("numLeafNodes", "num_leaf_nodes", None),
    ("haveModules", "have_modules", bool),
    ("haveMemory", "have_memory", bool),
    ("haveStateInput", "state_input", bool),
    ("haveMultilayerInput", "multilayer_input", bool),
    ("isMultilayerNetwork", "multilayer_network", bool),
    ("haveNetworkOfRun", "network_is_of_run", bool),
):
    _status_number(_method, _column, _convert)


def build_info():
    answer = _Answer()
    _lib.infomap_get(None, b"build", None, 0, answer.emit, None)
    return {"enabled_features": tuple(answer["enabled_features"])}


def run(flags):
    """The command line program. Returns its exit code."""
    answer = _Answer()
    _lib.infomap_main(_text(flags), _poll, answer.emit, None)
    answer.check()
    return answer.one("exit_code")


_log = None  # Kept as long as the engine has it


def _set_log_callback(callback):
    global _log
    if callback is not None and not callable(callback):
        raise RuntimeError("log callback must be callable (or None to uninstall)")
    log = (
        _Log(0)
        if callback is None
        else _Log(lambda level, line: callback(level, line.decode("utf-8", "replace")))
    )
    _lib.infomap_set_log(log)
    _log = log


def _drain_log_queue():
    """Nothing is left in the queue: the engine hands it over before a call returns."""
