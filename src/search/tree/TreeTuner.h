/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef TREE_TUNER_H_
#define TREE_TUNER_H_

namespace infomap {

class PartitionSearch;

// Whether tuneTree() changes trees in this search. It does not if the codelength has terms besides
// those of the map equation, such as one for metadata, or in a search that is a part of another.
bool canTuneTree(const PartitionSearch& search);

/**
 * Let each node move to any module of a finished tree, wherever that is, and then each module to any
 * module on the level above it. The other parts of the search only move nodes within a module of the
 * level above, so what they once put in the wrong branch stays there.
 *
 * The tree is replaced only if its codelength gets shorter. Without more than two levels there is
 * nothing to do, as every module is then in reach of the two-level search.
 */
void tuneTree(PartitionSearch& search);

} // namespace infomap

#endif // TREE_TUNER_H_
