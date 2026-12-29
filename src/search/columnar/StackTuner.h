/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef STACK_TUNER_H_
#define STACK_TUNER_H_

namespace infomap {

class ColumnarProblem;
class ColumnarStack;

// Whether tuneBranches() can price moves: with no terms but those of the map equation and
// corrections that depend on the leaf modules alone, and no recorded teleportation
bool canTuneBranches(const ColumnarProblem& problem);

/**
 * Let each leaf node move to any lowest module, and then each module to any module on the level
 * above it, wherever that is in the hierarchy. The refinement only moves units within a module of
 * the level above, so what it once put in the wrong branch stays there.
 *
 * The number of levels is kept. Returns whether anything has moved.
 */
bool tuneBranches(ColumnarStack& stack, const ColumnarProblem& problem, double minGainOfSweep);

} // namespace infomap

#endif // STACK_TUNER_H_
