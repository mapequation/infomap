/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LEAF_MODULES_H_
#define LEAF_MODULES_H_

#include "InfomapIterator.h"
#include "../ModuleTree.h"

#include <algorithm>
#include <vector>

namespace infomap {

/**
 * Calls callback(leafNode, moduleIds) with a ResultNode for each leaf node, in the order of the tree.
 *
 * The first module id is that of the top module, and there is one for each of the levels of
 * modules. The modules on a level are numbered from 1 in the order of the tree. Where the leaf
 * node lies higher up than that level, its parent is its module there too.
 */
template <typename Callback>
void forEachLeafWithModules(const ModuleTree& tree, unsigned int numModuleLevels, Callback callback)
{
  std::vector<unsigned int> moduleIds(numModuleLevels, 0);
  unsigned int firstNewLevel = 1; // From which the next leaf node is in other modules than the last
  for (InfomapIterator it(tree); !it.isEnd(); ++it) {
    if (!it->isLeaf()) {
      firstNewLevel = std::min(firstNewLevel, std::max(it.depth(), 1U));
      continue;
    }
    for (; firstNewLevel <= numModuleLevels; ++firstNewLevel)
      ++moduleIds[firstNewLevel - 1];
    callback(*it, moduleIds);
  }
}

} // namespace infomap

#endif // LEAF_MODULES_H_
