/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MODULEPATHS_H_
#define MODULEPATHS_H_

#include <vector>

namespace infomap {

// The modules of each leaf node, from the top one to the lowest. The numbers need not be in
// sequence, but no module has the number of another one. A leaf node in the root itself has none.
using ModulePaths = std::vector<std::vector<int>>;

bool haveAnyModule(const ModulePaths& paths);

// A stack has all leaf nodes at the same depth, so a tree where they are not has to be changed to
// fit. Both functions first give each leaf node in the root itself a module of its own, and make a
// path longer by repeating its lowest module: that puts a module with one child above it.

/**
 * Make each path as long as the longest one. Nothing is lost, so the codelength of the tree is that of
 * the stack less what is charged for the modules that were added.
 * @return how many modules were added for each leaf node, not counting that of one in the root itself
 */
std::vector<int> padToLongest(ModulePaths& paths);

/**
 * Make each path as long as most of them are. The lowest modules of a longer path are removed. This
 * is the better start for a search: with paths as long as the longest one, most modules would have
 * one child.
 * @return whether the paths are not as they were given
 */
bool fitToMostCommonDepth(ModulePaths& paths);

} // namespace infomap

#endif // MODULEPATHS_H_
