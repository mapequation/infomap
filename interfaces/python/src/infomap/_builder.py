"""The methods that build a network, for :class:`Network` and :class:`Infomap`."""

from __future__ import annotations

import os
from typing import TYPE_CHECKING, Any

from ._logging import engine_log_routing as _engine_log_routing
from ._network_input import (
    LINKS,
    MULTILAYER_INTER_LINKS,
    MULTILAYER_INTRA_LINKS,
    MULTILAYER_LINKS,
    add_link,
    add_links,
    add_nodes,
    add_state_nodes,
    set_meta_data,
    set_names,
)
from .errors import NetworkParseError, _translate_engine_errors

if TYPE_CHECKING:
    from typing import Self

    from ._core import NetworkInput


class _NetworkBuilder:
    """Adds nodes and links to ``_input``.

    The methods return ``self``, so that calls can be chained. Rows of many nodes
    or links go to the engine as columns, or as the NumPy matrix they are in.
    """

    _input: NetworkInput

    def read_file(
        self, filename: str | os.PathLike[str], accumulate: bool = True
    ) -> Self:
        """Read a network file.

        Parameters
        ----------
        filename : str or os.PathLike
        accumulate : bool, optional
            Add to the nodes and links that are there, which is the default, or replace
            them.

        Raises
        ------
        NetworkParseError
            If the file cannot be opened or read.
        """
        with _engine_log_routing(), _translate_engine_errors(NetworkParseError):
            self._input.readInputData(os.fsdecode(filename), accumulate)
        return self

    def add_node(
        self,
        node_id: int,
        name: str | None = None,
        teleportation_weight: float | None = None,
    ) -> Self:
        """Add a node.

        Parameters
        ----------
        node_id : int
        name : str, optional
        teleportation_weight : float, optional
            Node weight, used by ``to_nodes`` teleportation and by
            ``use_node_weights_as_flow``. A weight read later from a file for
            the same node replaces it.
        """
        add_nodes(self._input, [(node_id, name, teleportation_weight)])
        return self

    def add_nodes(self, nodes: Any) -> Self:
        """Add several nodes.

        Parameters
        ----------
        nodes : iterable or dict
            Node ids, or tuples ``(node_id, [name], [teleportation_weight])``. In a dict
            the keys are node ids, and the values names or ``(name,
            teleportation_weight)``.

        Examples
        --------
        >>> from infomap import Infomap
        >>> im = Infomap().add_nodes(range(4))
        >>> im = Infomap().add_nodes([(1, "Node 1"), (2, "Node 2", 0.2)])
        >>> im = Infomap().add_nodes({1: "Node 1", 2: ("Node 2", 0.2)})
        >>> im.names
        {1: 'Node 1', 2: 'Node 2'}
        """
        add_nodes(self._input, nodes)
        return self

    def add_state_node(
        self,
        state_id: int,
        node_id: int,
        name: str | None = None,
        teleportation_weight: float | None = None,
    ) -> Self:
        """Add a state node, and its physical node if it is new.

        Parameters
        ----------
        state_id : int
        node_id : int
            Id of the physical node.
        name : str, optional
            Name of the state node. :meth:`set_name` names the physical node.
        teleportation_weight : float, optional
            State node weight, as the third field of a ``*States`` line. Used by
            ``to_nodes`` teleportation and by ``use_node_weights_as_flow``.
        """
        add_state_nodes(self._input, [(state_id, node_id, name, teleportation_weight)])
        return self

    def add_state_nodes(self, state_nodes: Any) -> Self:
        """Add several state nodes.

        Parameters
        ----------
        state_nodes : iterable of tuples or dict
            Tuples ``(state_id, node_id, [name], [teleportation_weight])``, or a dict
            ``{state_id: node_id}``.

        Examples
        --------
        >>> from infomap import Infomap
        >>> im = Infomap().add_state_nodes([(1, 1), (2, 1), (3, 2)])
        >>> im = Infomap().add_state_nodes({1: 1, 2: 1, 3: 2})
        """
        add_state_nodes(self._input, state_nodes)
        return self

    def set_name(self, node_id: int, name: str | None) -> Self:
        """Set the name of a node.

        Parameters
        ----------
        node_id : int
        name : str
        """
        set_names(self._input, [(node_id, name)])
        return self

    def set_names(self, names: Any) -> Self:
        """Set the names of several nodes.

        Parameters
        ----------
        names : iterable of tuples or dict
            Tuples ``(node_id, name)``, or a dict ``{node_id: name}``.

        Examples
        --------
        >>> from infomap import Infomap
        >>> im = Infomap().set_names([(1, "Node 1"), (2, "Node 2")])
        >>> im = Infomap().set_names({1: "Node 1", 2: "Node 2"})
        >>> im.names
        {1: 'Node 1', 2: 'Node 2'}
        """
        set_names(self._input, names)
        return self

    def add_link(self, source_id: int, target_id: int, weight: float = 1.0) -> Self:
        """Add a link, and its nodes if they are new.

        Parameters
        ----------
        source_id : int
        target_id : int
        weight : float, optional
        """
        add_link(self._input, source_id, target_id, weight)
        return self

    def add_links(self, links: Any) -> Self:
        """Add several links.

        Parameters
        ----------
        links : iterable of tuples or numpy.ndarray
            Tuples ``(source_id, target_id, [weight])``, or an array with these 2 or 3
            columns.

        Examples
        --------
        >>> import numpy as np
        >>> from infomap import Infomap
        >>> im = Infomap().add_links([(1, 2), (1, 3)])
        >>> im = im.add_links(np.array([[2, 3, 1.0], [3, 4, 2.0]]))
        >>> im.num_links
        4
        """
        add_links(self._input, links, LINKS)
        return self

    def remove_links(self, links: Any) -> Self:
        """Remove several links.

        Parameters
        ----------
        links : iterable of tuples
            Tuples ``(source_id, target_id)``.

        Examples
        --------
        >>> from infomap import Infomap
        >>> links = [(1, 2), (1, 3)]
        >>> im = Infomap().add_links(links).remove_links(links)
        >>> im.num_links
        0
        """
        for link in links:
            self._input.removeLink(*link)
        return self

    def add_multilayer_link(
        self,
        source_multilayer_node: Any,
        target_multilayer_node: Any,
        weight: float = 1.0,
    ) -> Self:
        """Add a link between two nodes, each in a layer.

        The link is used as it is. :meth:`add_multilayer_intra_link` and
        :meth:`add_multilayer_inter_link` add links within a layer and between layers,
        and leave more to Infomap.

        Parameters
        ----------
        source_multilayer_node : tuple of int, or MultilayerNode
            ``(layer_id, node_id)``
        target_multilayer_node : tuple of int, or MultilayerNode
            ``(layer_id, node_id)``
        weight : float, optional

        Examples
        --------
        >>> from infomap import Infomap, MultilayerNode
        >>> im = Infomap().add_multilayer_link((0, 1), (1, 2))
        >>> source, target = MultilayerNode(layer_id=0, node_id=1), MultilayerNode(1, 2)
        >>> im = Infomap().add_multilayer_link(source, target)
        """
        source_layer_id, source_node_id = source_multilayer_node
        target_layer_id, target_node_id = target_multilayer_node
        self._input.addMultilayerLink(
            source_layer_id, source_node_id, target_layer_id, target_node_id, weight
        )
        return self

    def add_multilayer_links(self, links: Any) -> Self:
        """Add several links as with :meth:`add_multilayer_link`.

        Parameters
        ----------
        links : iterable of tuples or numpy.ndarray
            Tuples ``(source_node, target_node, [weight])``, or an array with the
            columns ``source_layer_id, source_node_id, target_layer_id, target_node_id,
            [weight]``.

        Examples
        --------
        >>> from infomap import Infomap
        >>> links = [((0, 1), (1, 2)), ((0, 3), (1, 2))]
        >>> im = Infomap().add_multilayer_links(links)
        """
        add_links(self._input, links, MULTILAYER_LINKS)
        return self

    def add_multilayer_intra_link(
        self,
        layer_id: int,
        source_node_id: int,
        target_node_id: int,
        weight: float = 1.0,
    ) -> Self:
        """Add a link within a layer.

        Without links between layers, Infomap couples the layers itself: in each step
        the random walker moves to another layer of the node it is at with the
        probability ``multilayer_relax_rate``, which is 0.15 by default.

        A multilayer network runs with directed links, so a link is added in both
        directions unless the network is directed.

        Parameters
        ----------
        layer_id : int
        source_node_id : int
        target_node_id : int
        weight : float, optional

        Examples
        --------
        >>> from infomap import Infomap
        >>> im = (
        ...     Infomap()
        ...     .add_multilayer_intra_link(1, 1, 2)
        ...     .add_multilayer_intra_link(1, 2, 3)
        ...     .add_multilayer_intra_link(2, 1, 3)
        ...     .add_multilayer_intra_link(2, 3, 4)
        ... )
        """
        self._input.addMultilayerIntraLink(
            layer_id, source_node_id, target_node_id, weight
        )
        return self

    def add_multilayer_intra_links(self, links: Any) -> Self:
        """Add several links as with :meth:`add_multilayer_intra_link`.

        Parameters
        ----------
        links : iterable of tuples or numpy.ndarray
            Tuples ``(layer_id, source_node_id, target_node_id, [weight])``, or an array
            with these 3 or 4 columns.

        Examples
        --------
        Two layers that share physical node ``1``. A multilayer result assigns
        modules to state nodes, one per (layer, node), so read it with
        ``states=True``:

        >>> import infomap
        >>> network = infomap.Network()
        >>> _ = network.add_multilayer_intra_links([
        ...     (1, 1, 2), (1, 2, 3), (1, 3, 1),  # layer 1: nodes 1, 2, 3
        ...     (2, 1, 4), (2, 4, 5), (2, 5, 1),  # layer 2: nodes 1, 4, 5
        ... ])
        >>> result = infomap.run(network, seed=123)
        >>> for node in result.nodes(states=True):
        ...     print(node.layer_id, node.node_id, node.module_id)
        1 1 1
        1 2 1
        1 3 1
        2 4 2
        2 5 2
        2 1 2

        Node ``1`` is in both modules, once per layer.
        """
        add_links(self._input, links, MULTILAYER_INTRA_LINKS)
        return self

    def add_multilayer_inter_link(
        self,
        source_layer_id: int,
        node_id: int,
        target_layer_id: int,
        weight: float = 1.0,
    ) -> Self:
        """Add a link between two layers, at a node that is in both.

        The random walker does not stop at the node in the other layer. Infomap spreads
        the link out over the steps the walker can take from there.

        The link is added in both directions unless the network is directed, as with
        :meth:`add_multilayer_intra_link`.

        Parameters
        ----------
        source_layer_id : int
        node_id : int
        target_layer_id : int
        weight : float, optional

        Examples
        --------
        >>> from infomap import Infomap
        >>> im = (
        ...     Infomap()
        ...     .add_multilayer_inter_link(1, 1, 2)
        ...     .add_multilayer_inter_link(2, 3, 1)
        ... )
        """
        self._input.addMultilayerInterLink(
            source_layer_id, node_id, target_layer_id, weight
        )
        return self

    def add_multilayer_inter_links(self, links: Any) -> Self:
        """Add several links as with :meth:`add_multilayer_inter_link`.

        Parameters
        ----------
        links : iterable of tuples or numpy.ndarray
            Tuples ``(source_layer_id, node_id, target_layer_id, [weight])``, or an
            array with these 3 or 4 columns.

        Examples
        --------
        >>> from infomap import Infomap
        >>> links = [(1, 1, 2), (1, 2, 2, 2.0), (2, 3, 1)]
        >>> im = Infomap().add_multilayer_inter_links(links)
        """
        add_links(self._input, links, MULTILAYER_INTER_LINKS)
        return self

    def remove_multilayer_link(self):
        """Not supported. Build the network again without the link.

        Raises
        ------
        NotImplementedError
            Always.
        """
        raise NotImplementedError(
            "Removing multilayer links is not supported by the Python API."
        )

    def set_meta_data(self, node_id: Any, meta_category: int | None = None) -> Self:
        """Set integer metadata for one node, or for many at once.

        Examples
        --------

        >>> from infomap import Infomap, Options
        >>> im = (
        ...     Infomap(num_trials=10)
        ...     .add_links((
        ...         (1, 2), (1, 3), (2, 3),
        ...         (3, 4),
        ...         (4, 5), (4, 6), (5, 6)
        ...     ))
        ...     .set_meta_data({1: 0, 2: 0, 3: 1})
        ...     .set_meta_data(4, 1)
        ...     .set_meta_data(5, 0)
        ...     .set_meta_data(6, 0)
        ... )
        >>> result = im.run(options=Options(meta_data_rate=0))
        >>> result.num_top_modules
        2
        >>> result = im.run(options=Options(meta_data_rate=2))
        >>> result.num_top_modules
        3


        Parameters
        ----------
        node_id : int or mapping
            A node id, or a ``{node_id: meta_category}`` mapping to assign
            metadata to several nodes in one call, as in
            :meth:`Network.set_meta_data`.
        meta_category : int, optional
            The meta category, when ``node_id`` is a single node id (ignored
            when ``node_id`` is a mapping).
        """
        set_meta_data(self._input, node_id, meta_category)
        return self

    @property
    def network(self) -> Any:
        """The underlying SWIG state network.

        Exposed so the graph adapters (which reach for
        ``infomap.network.add_multilayer_node`` / ``add_multilayer_state_link``)
        work identically when building onto a :class:`Network` or an
        :class:`Infomap`.

        An escape hatch, not the supported build surface. Its functions do not
        explain what is wrong with an id or a weight that they refuse. Build
        with the ``add_*`` and ``remove_*`` methods instead.
        """
        return self._input.network

    @property
    def bipartite_start_id(self) -> int:
        """Get or set the bipartite start id.

        Examples
        --------

        >>> from infomap import Infomap
        >>> im = (
        ...     Infomap(num_trials=10)
        ...     .add_nodes({1: "Left 1", 2: "Left 2", 3: "Right 3", 4: "Right 4"})
        ...     .add_links([(1, 3), (1, 4), (2, 4)])
        ... )
        >>> im.bipartite_start_id = 3
        >>> result = im.run()
        >>> result.codelength
        0.9183

        Returns
        -------
        int
            The node id where the second node type starts.
        """
        return self._input.bipartiteStartId()

    @bipartite_start_id.setter
    def bipartite_start_id(self, start_id: int) -> None:
        self._input.setBipartiteStartId(start_id)
