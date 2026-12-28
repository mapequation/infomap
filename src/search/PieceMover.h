/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PIECEMOVER_H_
#define PIECEMOVER_H_

#include "HierarchyPartition.h"

namespace infomap {

class StackScorer;
class UnitMover;
struct ModulePieces;

/**
 * Moves pieces of modules to the modules where they belong, at any level of a hierarchy.
 *
 * A piece can go to any module or to a new one, also under another parent. So this splits modules,
 * and moves groups of units from one to another.
 */
class PieceMover {
public:
  // The mover is one for the leaf nodes of the problem
  PieceMover(const StackScorer& scorer, UnitMover& mover) : m_scorer(scorer), m_mover(mover) {}

  // Move pieces of the modules of level k + 1, which are groups of units in level k. Returns whether
  // the codelength got shorter. If not the partition is as it was.
  bool improve(HierarchyPartition& partition, int k, const ModulePieces& pieces) const;

private:
  const StackScorer& m_scorer;
  UnitMover& m_mover;
};

} // namespace infomap

#endif // PIECEMOVER_H_
