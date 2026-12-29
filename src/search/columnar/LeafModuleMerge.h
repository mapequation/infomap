/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LEAFMODULEMERGE_H_
#define LEAFMODULEMERGE_H_

namespace infomap {

class ColumnarProblem;
class ColumnarStack;

/**
 * Merge the lowest modules of a stack, two and two within the same parent, as long as the codelength
 * gets shorter by it.
 *
 * It is for corrections that reward large modules, as that for the physical nodes of state nodes:
 * two modules with many of those in common can gain from a merge although each leaf node that moves
 * alone makes it worse. A search with the map equation alone has settled all merges already, so
 * nothing is done without such a correction, unless `isGivenPartition` tells that the modules come
 * from somewhere else.
 * @return whether any were merged
 */
bool mergeLeafModules(ColumnarStack& stack, const ColumnarProblem& problem, bool isGivenPartition);

} // namespace infomap

#endif // LEAFMODULEMERGE_H_
