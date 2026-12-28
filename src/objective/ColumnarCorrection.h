/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARCORRECTION_H_
#define COLUMNARCORRECTION_H_

#include "MoveCandidates.h"
#include "../core/IdVector.h"

#include <cstddef>
#include <memory>

namespace infomap {

class ColumnarStack;
struct StackBreakdown;

/**
 * A term that is added to the map equation in the columnar search.
 *
 * The objective is the map equation and any number of corrections, so they can be combined. In the
 * other search engine each objective is a class of its own.
 *
 * A correction prices a whole stack. One that says which leaf nodes belong together also takes part
 * in the move loop: it keeps what it needs to know of each module, and gives the change if a unit
 * moves or two modules merge. The units are leaf nodes, or after setUnits() groups of them.
 */
class ColumnarCorrection {
public:
  virtual ~ColumnarCorrection() = default;

  // The term for a stack. If `breakdown` is given, what each module and the root is charged is
  // added to it.
  virtual double termOf(const ColumnarStack& stack, StackBreakdown* breakdown) const = 0;
  double termOf(const ColumnarStack& stack) const { return termOf(stack, nullptr); }

  // Whether the term depends on the lowest modules alone, and is charged to them and the root
  virtual bool readsLeafPartitionOnly() const { return false; }

  // Whether the term depends on the top modules alone. Then it takes part only in a search for those,
  // and no top module is dissolved.
  virtual bool chargesTopLevelOnly() const { return false; }
  // The number of top modules that the correction steers to, or 0
  virtual int targetTopModules() const { return 0; }
  // For a search for top modules that has no corrections of its own, or null if this has no part in it
  virtual std::unique_ptr<ColumnarCorrection> topLevelCopy() const { return nullptr; }

  // For a search in a part of the network: the same for these leaf nodes, numbered by their place in
  // the list. Null for a correction that has no part in it.
  virtual std::unique_ptr<ColumnarCorrection> sliceForLeaves(const IdVector<int>& /*leaves*/) const { return nullptr; }

  // What the correction looks at in each leaf node, as its category or physical node. Null if it
  // looks at none. Modules with an attribute in common can gain from a merge even if they have no
  // links, and more the larger they are.
  virtual const IdVector<int>* leafAttribute() const { return nullptr; }

  // Moves of units

  virtual bool participatesInMoveLoop() const { return false; }
  bool inMoveLoop(bool isForTopModules) const { return participatesInMoveLoop() && (isForTopModules || !chargesTopLevelOnly()); }

  // Whether the units can be groups of leaf nodes
  virtual bool participatesInModuleMoves() const { return false; }
  virtual void setUnits(const IdVector<int>& /*leafToUnit*/, int /*numUnits*/) {}
  virtual void resetUnitsToLeaves() {}

  // Start from this partition, and return its term
  virtual double initMoveLoop(const IdVector<int>& /*unitModule*/, int /*numModules*/) { return 0.0; }

  // What is the same for all modules that a unit can move to. The caller has it, so that several
  // threads can price units side by side.
  struct VisitCache {
    bool filled = false;
    double oldTerm = 0.0; // The change of the module it leaves
    double unitTerm = 0.0;
  };

  // The change of the term if a unit moves
  virtual double moveDelta(int /*unit*/, int /*oldModule*/, int /*newModule*/, VisitCache& /*visit*/) const { return 0.0; }
  // The same for each candidate, which may include the module that the unit is in
  virtual void moveDeltas(int unit, int oldModule, const MoveCandidates& candidates, const IdVector<int>& /*unitModule*/, VisitCache& visit, double* deltas) const
  {
    for (std::size_t i = 0; i < candidates.size(); ++i)
      deltas[i] = moveDelta(unit, oldModule, candidates.list()[i].module, visit);
  }
  // Bring what moveDeltas() reads for a unit into the cache
  virtual void prefetchMoveDeltas(int /*unit*/) const {}
  virtual void applyMove(int /*unit*/, int /*oldModule*/, int /*newModule*/) {}

  // Modules to consider for a leaf node besides those that it has links to. prepareMoveTargets() is
  // called first, so that proposeMoveTargets() changes nothing and can run on several threads. The
  // module that the leaf node is in may be among them.
  virtual bool proposesMoveTargets() const { return false; }
  virtual void prepareMoveTargets(int /*leaf*/, const IdVector<int>& /*leafModule*/) {}
  virtual void proposeMoveTargets(int /*leaf*/, IdVector<int>& /*modules*/) const {}

  // Merges of the modules that the moves gave

  // After initMoveLoop() and any moves, with the partition as it is now. No moves may follow.
  virtual void prepareMerges(const IdVector<int>& /*leafModule*/, int /*numModules*/) {}
  // The change of the term. Other merges can only make it larger.
  virtual double mergeDelta(int /*from*/, int /*into*/) const { return 0.0; }
  // At most mergeDelta(), and faster if that is slow
  virtual double mergeDeltaLowerBound(int from, int into) const { return mergeDelta(from, into); }
  virtual void applyMerge(int /*from*/, int /*into*/) {}

  // Modules that are dissolved, with their children given to their parent. Only modules of modules
  // are, so this matters to a term that depends on which codebooks there are.

  // How much lower the term gets
  virtual double dissolveGainPerInternalNode() const { return 0.0; }
  // The part of the term on a module of modules or the root. The root and a module with no other
  // top module beside or above it are never exited, and need no codeword for that.
  virtual double dissolveNodeCharge(int /*numChildren*/, bool /*hasExitCodeword*/) const { return 0.0; }
};

} // namespace infomap

#endif // COLUMNARCORRECTION_H_
