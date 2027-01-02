/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MODULESPLIT_H_
#define MODULESPLIT_H_

#include "HierarchyPartition.h"
#include "LeafPartition.h"
#include "ModulePieces.h"
#include "PieceMover.h"
#include "../../core/IdVector.h"

#include <cstddef>
#include <limits>
#include <map>

namespace infomap {

class StackScorer;
class UnitMover;

/**
 * Finds modules that are better in parts: it searches for modules inside each module, and lets the
 * pieces that this gives move to where they belong.
 *
 * It is for the end of a run. A search inside each module is slow, so what was found is remembered.
 * The same pieces often fit other modules too when the partition has changed a little.
 */
class ModuleSplit {
public:
  struct Options {
    // Whether to search for new pieces, which takes most of the time. If not, only pieces that are
    // known are used.
    bool searches = true;
    // The most passes of each search, or 0 for no limit. With 1 the pieces are the smallest.
    unsigned int maxPasses = 0;
    // A module with this many leaf nodes or more is one piece
    double leavesToSkip = std::numeric_limits<double>::infinity();
    // The share of the codelength that a search has to gain for another one to be made, if it is a
    // search in the whole network. In a part of it, the same share of that.
    double minGain = 0.0;
  };

  // The mover is one for the leaf nodes of the problem
  ModuleSplit(const StackScorer& scorer, UnitMover& mover, const Options& options) : m_scorer(scorer), m_pieceMover(scorer, mover), m_options(options) {}

  // Split modules of level k + 1. With `searches` false no search is made this time. Returns whether
  // the codelength got shorter. If not the partition is as it was.
  bool improve(HierarchyPartition& partition, int k, bool searches = true);

private:
  struct KnownPieces {
    IdVector<int> pieceOfUnit; // Empty before the first search
    bool searchPays = true; // Whether the last search was worth its time
  };
  struct SearchResult {
    ModulePieces pieces;
    std::size_t numUnitsSearched = 0; // Not counting modules that were remembered
  };

  SearchResult searchInModules(const ColumnarStack& stack, int k);
  LeafPartition searchIn(const ColumnarStack& stack, int k, int module, const IdVector<int>& units, IdVector<int>& localId) const;

  const StackScorer& m_scorer;
  PieceMover m_pieceMover;
  Options m_options;
  IdVector<KnownPieces> m_known; // For the units of each level
  // What a search in a module gives depends only on the leaf nodes in it
  std::map<IdVector<int>, LeafPartition> m_partsOfLeaves;
};

} // namespace infomap

#endif // MODULESPLIT_H_
