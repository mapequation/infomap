/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef STACKNODES_H_
#define STACKNODES_H_

#include "ModulePaths.h"
#include "../../network/InitialPartition.h"

#include <vector>

namespace infomap {

class ColumnarStack;
class InfoNode;
class ModuleNode;
class LevelDissolution;

// A partition goes between a stack, which has numbered modules, and a tree of InfoNodes or a list of
// paths, where the leaf nodes have state ids. Leaf node i of the stack is leafNodes[i].

ModulePaths modulePathsOf(const std::vector<InfoNode*>& leafNodes);
// Empty if it is not a tree of these leaf nodes, all in modules
ModulePaths modulePathsOf(const NodePaths& tree, const std::vector<InfoNode*>& leafNodes);

NodePaths nodePathsOf(const ColumnarStack& stack, const std::vector<InfoNode*>& leafNodes);
// With the modules dissolved
NodePaths nodePathsOf(const ColumnarStack& stack, const LevelDissolution& dissolution, const std::vector<InfoNode*>& leafNodes);

/**
 * The node in the tree of each module of a stack, by level. Null for the modules that a leaf node got
 * from padToLongest(), and for one that is there for a leaf node in the root itself.
 * @param numAdded the result of padToLongest(), or empty if the paths were not changed. Then no module
 * is without a node.
 * @return empty if the tree of the leaf nodes is not the one in the stack
 */
std::vector<std::vector<ModuleNode*>> nodesOfStack(const ColumnarStack& stack, const std::vector<InfoNode*>& leafNodes, const std::vector<int>& numAdded = {});

} // namespace infomap

#endif // STACKNODES_H_
