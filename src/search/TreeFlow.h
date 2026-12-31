/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef TREE_FLOW_H_
#define TREE_FLOW_H_

namespace infomap {

class InfoNode;
class PartitionTree;

// Set all flow of the modules from the leaf nodes in them and their links
void aggregateFlow(PartitionTree& tree);

// Set only their recorded teleportation, which aggregateFlow() also does
void sumTeleportFlow(PartitionTree& tree);

// Set only their flow again, and not the flow that enters and exits them
void resetFlowOnModules(PartitionTree& tree);

} // namespace infomap

#endif // TREE_FLOW_H_
