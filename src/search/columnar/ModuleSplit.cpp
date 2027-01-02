/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ModuleSplit.h"
#include "ColumnarProblem.h"
#include "ColumnarTwoLevel.h"
#include "StackScorer.h"
#include "../../core/columnar/ColumnarBoundaryFlow.h"
#include "../../core/columnar/ColumnarIds.h"
#include "../../core/columnar/ColumnarStack.h"

#include <utility>

namespace infomap {

bool ModuleSplit::improve(HierarchyPartition& partition, int k, bool searches)
{
  ColumnarStack& stack = partition.stack;
  if (static_cast<int>(m_known.size()) <= k)
    m_known.resize(k + 1);
  KnownPieces& known = m_known[k];

  // The number of units changes when the modules below are split
  const bool hasKnown = static_cast<int>(known.pieceOfUnit.size()) == stack.size(k);
  if (hasKnown && m_pieceMover.improve(partition, k, piecesWithSameLabel(known.pieceOfUnit, stack.assign(k), stack.size(k + 1))))
    return true;
  if (!searches || !m_options.searches || (hasKnown && !known.searchPays))
    return false;

  const SearchResult found = searchInModules(stack, k);
  const double before = partition.codelength;
  const bool isImproved = m_pieceMover.improve(partition, k, found.pieces);
  const double minGain = m_options.minGain * before * static_cast<double>(found.numUnitsSearched) / m_scorer.problem().numLeaves();
  known.searchPays = isImproved && before - partition.codelength >= minGain;
  known.pieceOfUnit = found.pieces.pieceOfUnit;
  return isImproved;
}

ModuleSplit::SearchResult ModuleSplit::searchInModules(const ColumnarStack& stack, int k)
{
  const Groups unitsOf(stack.assign(k), stack.size(k + 1));
  SearchResult result;
  ModulePieces& pieces = result.pieces;
  pieces.pieceOfUnit.assign(stack.size(k), -1);
  IdVector<int> localId(stack.size(k), -1);
  IdVector<int> units;
  for (int module = 0; module < unitsOf.size(); ++module) {
    units.assign(unitsOf[module].begin(), unitsOf[module].end());
    if (units.empty())
      continue;
    if (units.size() == 1 || (k == 0 && static_cast<double>(units.size()) >= m_options.leavesToSkip)) {
      const int piece = pieces.add(module);
      for (const int unit : units)
        pieces.pieceOfUnit[unit] = piece;
      continue;
    }

    LeafPartition searched;
    const LeafPartition* parts = &searched;
    const auto remembered = k == 0 ? m_partsOfLeaves.find(units) : m_partsOfLeaves.end();
    if (remembered != m_partsOfLeaves.end()) {
      parts = &remembered->second;
    } else {
      searched = searchIn(stack, k, module, units, localId);
      result.numUnitsSearched += units.size();
      if (k == 0)
        parts = &m_partsOfLeaves.emplace(units, std::move(searched)).first->second;
    }
    const int firstPiece = pieces.size();
    for (std::size_t i = 0; i < units.size(); ++i)
      pieces.pieceOfUnit[units[i]] = firstPiece + parts->module[i];
    pieces.module.insert(pieces.module.end(), static_cast<std::size_t>(parts->numModules), module);
  }
  return result;
}

// The leaf nodes are not tuned: the pieces only have to be about right, as the leaf nodes are moved
// one by one after this
LeafPartition ModuleSplit::searchIn(const ColumnarStack& stack, int k, int module, const IdVector<int>& units, IdVector<int>& localId) const
{
  const auto unitFlow = k == 0 ? ColumnarBoundaryFlow::UnitFlow::visits : ColumnarBoundaryFlow::UnitFlow::enters;
  const ColumnarProblem& whole = m_scorer.problem();
  ColumnarProblem part = whole.part(ColumnarBoundaryFlow::slice(stack.level(k), units, unitFlow, localId), stack.level(k + 1).exit[module]);
  if (k == 0)
    part.addCorrectionsForLeaves(whole, units);
  TwoLevelOptions options;
  options.maxPasses = k == 0 ? m_options.maxPasses : 0;
  options.tunesLeaves = false;
  return ColumnarTwoLevel(part).optimize(options);
}

} // namespace infomap
