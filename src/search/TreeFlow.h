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
class PartitionSearch;

// Set the enter and exit flow of the leaf nodes from their links and the teleportation
void initEnterExitFlow(PartitionSearch& search);

// Set all flow of the modules from the leaf nodes in them and their links
void aggregateFlow(PartitionSearch& search);

// Set only their flow again, and not the flow that enters and exits them
void resetFlowOnModules(PartitionSearch& search);

// The children of the root are modules in the tree of another search, and the search groups them
// by the flow that enters them
void useEnterFlowAsFlow(InfoNode& root);

} // namespace infomap

#endif // TREE_FLOW_H_
