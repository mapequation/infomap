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
        """Read network data from file.

        Parameters
        ----------
        filename : str or os.PathLike
        accumulate : bool, optional
            If the network data should be accumulated to already added
            nodes and links. Default ``True``.

        Raises
        ------
        NetworkParseError
            If the file cannot be opened or its content cannot be parsed.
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

        See Also
        --------
        set_name
        add_nodes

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
        """Add nodes.

        See Also
        --------
        add_node

        Examples
        --------
        Add nodes

        >>> from infomap import Infomap
        >>> im = Infomap().add_nodes(range(4))


        Add named nodes

        >>> from infomap import Infomap
        >>> nodes = (
        ...     (1, "Node 1"),
        ...     (2, "Node 2"),
        ...     (3, "Node 3")
        ... )
        >>> im = Infomap().add_nodes(nodes)
        >>> im.names
        {1: 'Node 1', 2: 'Node 2', 3: 'Node 3'}


        Add named nodes with teleportation weights

        >>> from infomap import Infomap
        >>> nodes = (
        ...     (1, "Node 1", 0.5),
        ...     (2, "Node 2", 0.2),
        ...     (3, "Node 3", 0.8)
        ... )
        >>> im = Infomap().add_nodes(nodes)
        >>> im.names
        {1: 'Node 1', 2: 'Node 2', 3: 'Node 3'}

        Add named nodes using dict

        >>> from infomap import Infomap
        >>> nodes = {
        ...     1: "Node 1",
        ...     2: "Node 2",
        ...     3: "Node 3"
        ... }
        >>> im = Infomap().add_nodes(nodes)
        >>> im.names
        {1: 'Node 1', 2: 'Node 2', 3: 'Node 3'}


        Add named nodes with teleportation weights using dict

        >>> from infomap import Infomap
        >>> nodes = {
        ...     1: ("Node 1", 0.5),
        ...     2: ("Node 2", 0.2),
        ...     3: ("Node 3", 0.8)
        ... }
        >>> im = Infomap().add_nodes(nodes)
        >>> im.names
        {1: 'Node 1', 2: 'Node 2', 3: 'Node 3'}


        Parameters
        ----------
        nodes : iterable of tuples or iterable of int or dict
            Iterable of tuples on the form
            ``(node_id, [name], [teleportation_weight])``.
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
        """Add a state node.

        Notes
        -----
        If a physical node with id node_id does not exist, it will be created.
        If you want to name the physical node, use ``set_name``.

        Parameters
        ----------
        state_id : int
        node_id : int
            Id of the physical node the state node should be added to.
        name : str, optional
            Name of the state node itself, as opposed to the physical node.
        teleportation_weight : float, optional
            State node weight, as the third field of a ``*States`` line: used
            by ``to_nodes`` teleportation and by ``use_node_weights_as_flow``.
        """
        add_state_nodes(self._input, [(state_id, node_id, name, teleportation_weight)])
        return self

    def add_state_nodes(self, state_nodes: Any) -> Self:
        """Add state nodes.

        See Also
        --------
        add_state_node

        Examples
        --------
        With tuples

        >>> from infomap import Infomap
        >>> states = (
        ...     (1, 1),
        ...     (2, 1),
        ...     (3, 2)
        ... )
        >>> im = Infomap().add_state_nodes(states)


        With dict

        >>> from infomap import Infomap
        >>> states = {
        ...     1: 1,
        ...     2: 1,
        ...     3: 2
        ... }
        >>> im = Infomap().add_state_nodes(states)


        Parameters
        ----------
        state_nodes : iterable of tuples or dict of int: int
            Iterable of tuples of the form ``(state_id, node_id)``,
            ``(state_id, node_id, name)`` or
            ``(state_id, node_id, name, teleportation_weight)``, or dict of
            the form ``{state_id: node_id}``.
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
        """Set names to several nodes at once.

        Examples
        --------
        With tuples

        >>> from infomap import Infomap
        >>> names = (
        ...     (1, "Node 1"),
        ...     (2, "Node 2")
        ... )
        >>> im = Infomap().set_names(names)
        >>> im.names
        {1: 'Node 1', 2: 'Node 2'}


        With dict

        >>> from infomap import Infomap
        >>> names = {
        ...     1: "Node 1",
        ...     2: "Node 2"
        ... }
        >>> im = Infomap().set_names(names)
        >>> im.names
        {1: 'Node 1', 2: 'Node 2'}


        See Also
        --------
        set_name, names

        Parameters
        ----------
        names : iterable of tuples or dict of int: str
            Iterable of tuples on the form ``(node_id, name)``
            or dict of the form ``{node_id: name}``.
        """
        set_names(self._input, names)
        return self

    def add_link(self, source_id: int, target_id: int, weight: float = 1.0) -> Self:
        """Add a link.

        Notes
        -----
        If the source or target nodes does not exist, they will be created.

        See Also
        --------
        remove_link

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

        Examples
        --------

        >>> from infomap import Infomap
        >>> links = (
        ...     (1, 2),
        ...     (1, 3)
        ... )
        >>> import numpy as np
        >>> im = (
        ...     Infomap()
        ...     .add_links(links)
        ...     .add_links(np.array([[2, 3, 1.0], [3, 4, 2.0]]))
        ... )


        See Also
        --------
        add_link
        remove_link

        Parameters
        ----------
        links : iterable of tuples or numpy.ndarray
            Iterable of tuples of int of the form
            ``(source_id, target_id, [weight])``. NumPy arrays must be
            2-dimensional with 2 or 3 columns, where the first two columns are
            source and target ids and the optional third column is link weight.
        """
        add_links(self._input, links, LINKS)
        return self

    def remove_links(self, links: Any) -> Self:
        """Remove several links.

        Examples
        --------

        >>> from infomap import Infomap
        >>> links = (
        ...     (1, 2),
        ...     (1, 3)
        ... )
        >>> im = Infomap().add_links(links).remove_links(links)
        >>> im.num_links
        0


        See Also
        --------
        remove_link

        Parameters
        ----------
        links : iterable of tuples
            Iterable of tuples of the form ``(source_id, target_id)``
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
        """Add a multilayer link.

        Adds a link between layers in a multilayer network.

        Examples
        --------
        Usage with tuples:

        >>> from infomap import Infomap
        >>> source_multilayer_node = (0, 1) # layer_id, node_id
        >>> target_multilayer_node = (1, 2) # layer_id, node_id
        >>> im = (
        ...     Infomap()
        ...     .add_multilayer_link(source_multilayer_node, target_multilayer_node)
        ... )


        Usage with MultilayerNode

        >>> from infomap import Infomap, MultilayerNode
        >>> source_multilayer_node = MultilayerNode(layer_id=0, node_id=1)
        >>> target_multilayer_node = MultilayerNode(layer_id=1, node_id=2)
        >>> im = (
        ...     Infomap()
        ...     .add_multilayer_link(source_multilayer_node, target_multilayer_node)
        ... )

        Notes
        -----
        This is the full multilayer format that supports both undirected
        and directed links. Infomap will not make any changes to the network.

        Parameters
        ----------
        source_multilayer_node : tuple of int, or MultilayerNode
            If passed a tuple, it should be of the format
            ``(layer_id, node_id)``.
        target_multilayer_node : tuple of int, or MultilayerNode
            If passed a tuple, it should be of the format
            ``(layer_id, node_id)``.
        weight : float, optional

        """
        source_layer_id, source_node_id = source_multilayer_node
        target_layer_id, target_node_id = target_multilayer_node
        self._input.addMultilayerLink(
            source_layer_id, source_node_id, target_layer_id, target_node_id, weight
        )
        return self

    def add_multilayer_links(self, links: Any) -> Self:
        """Add several multilayer links.

        Examples
        --------

        >>> from infomap import Infomap
        >>> links = (
        ...     ((0, 1), (1, 2)),
        ...     ((0, 3), (1, 2))
        ... )
        >>> im = Infomap().add_multilayer_links(links)


        See Also
        --------
        add_multilayer_link

        Parameters
        ----------
        links : iterable of tuples
            Iterable of tuples of the form
            ``(source_node, target_node, [weight])``. NumPy arrays must be
            2-dimensional with 4 or 5 columns of the form
            ``(source_layer_id, source_node_id, target_layer_id,
            target_node_id, [weight])``.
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
        """Add an intra-layer link.

        Adds a link within a layer in a multilayer network.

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

        Notes
        -----
        This multilayer format requires a directed network, so if
        the directed flag is not present, it will add all links
        also in their opposite direction to transform the undirected
        input to directed. If no inter-layer links are added, Infomap
        will simulate those by relaxing the random walker's constraint
        to its current layer. The final state network will be generated
        on run, which will clear the temporary data structure that holds
        the provided intra-layer links.

        Parameters
        ----------
        layer_id : int
        source_node_id : int
        target_node_id : int
        weight : float, optional


        """
        self._input.addMultilayerIntraLink(
            layer_id, source_node_id, target_node_id, weight
        )
        return self

    def add_multilayer_intra_links(self, links: Any) -> Self:
        """Add several intra-layer links.

        With intra-layer links only, Infomap couples the layers itself: at each
        step the random walker relaxes to another layer of its current physical
        node with probability ``multilayer_relax_rate`` (default ``0.15``).
        Add explicit couplings with :meth:`add_multilayer_inter_links` instead.

        Parameters
        ----------
        links : iterable of tuples
            Iterable of tuples of the form
            ``(layer_id, source_node_id, target_node_id, [weight])``.
            NumPy arrays must be 2-dimensional with 3 or 4 columns.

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
        ``result.to_dataframe(states=True)`` gives the same rows as a table,
        with ``state_id`` and ``layer_id`` columns.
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
        """Add an inter-layer link.

        Adds a link between two layers in a multilayer network.
        The link is specified through a shared physical node, but
        that jump will not be recorded so Infomap will spread out
        this link to the next possible steps for the random walker
        in the target layer.


        Notes
        -----
        This multilayer format requires a directed network, so if
        the directed flag is not present, it will add all links
        also in their opposite direction to transform the undirected
        input to directed. If no inter-layer links are added, Infomap
        will simulate these by relaxing the random walker's constraint
        to its current layer. The final state network will be generated
        on run, which will clear the temporary data structure that holds
        the provided inter-layer links.

        Examples
        --------

        >>> from infomap import Infomap
        >>> im = (
        ...     Infomap()
        ...     .add_multilayer_inter_link(1, 1, 2)
        ...     .add_multilayer_inter_link(1, 2, 2)
        ...     .add_multilayer_inter_link(2, 1, 1)
        ...     .add_multilayer_inter_link(2, 3, 1)
        ... )

        Parameters
        ----------
        source_layer_id : int
        node_id : int
        target_layer_id : int
        weight : float, optional

        """
        self._input.addMultilayerInterLink(
            source_layer_id, node_id, target_layer_id, weight
        )
        return self

    def add_multilayer_inter_links(self, links: Any) -> Self:
        """Add several inter-layer links.

        Examples
        --------

        >>> from infomap import Infomap
        >>> links = (
        ...     (1, 1, 2),
        ...     (1, 2, 2, 2.0),
        ...     (2, 3, 1),
        ... )
        >>> im = Infomap().add_multilayer_inter_links(links)

        See Also
        --------
        add_multilayer_inter_link

        Parameters
        ----------
        links : iterable of tuples
            Iterable of tuples of the form
            ``(source_layer_id, node_id, target_layer_id, [weight])``.
            NumPy arrays must be 2-dimensional with 3 or 4 columns.
        """
        add_links(self._input, links, MULTILAYER_INTER_LINKS)
        return self

    def remove_multilayer_link(self):
        """Unsupported operation kept for interface parity.

        Raises
        ------
        NotImplementedError
            Always; removing multilayer links is not supported by the
            Python API. Rebuild the network without the link instead.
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
