"""The teleportation of ``--regularized`` on bipartite networks, as steps between nodes.

The walker lands on the side of the network that it is not on. The reference codelength
knows recorded teleportation that can land on any node only, so here each pair of nodes
gets a link that carries what teleports between them.
"""

from __future__ import annotations

from dataclasses import replace

from reference_codelength import Partition


def teleport_to_other_side(result, partition: Partition, features) -> Partition:
    """The same partition, with its teleportation to the other side among the links.

    ``features`` has the ids of the nodes on one side. The teleport weight of a node is the
    share that lands on it of all that lands on its side. What teleports from a node is what
    exits it and does not follow a link. Markov time scales the links but not the
    teleportation, so the links that carry it are given that much less.
    """
    nodes = {node.state_id: node.data for node in result.tree() if node.is_leaf}
    teleporting = {node_id: data.exit_flow for node_id, data in nodes.items()}
    for source, target, flow in partition.links:
        flow *= partition.markov_time
        if partition.undirected_links:
            teleporting[source] -= flow / 2
            teleporting[target] -= flow / 2
        else:
            teleporting[source] -= flow

    steps = [
        (source, target, flow * data.teleport_weight / partition.markov_time)
        for source, flow in teleporting.items()
        for target, data in nodes.items()
        if (source in features) != (target in features)
    ]
    return replace(
        partition, links=partition.links + steps, recorded_teleportation=False
    )
