/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PieceMover.h"
#include "ColumnarProblem.h"
#include "ModulePieces.h"
#include "StackScorer.h"
#include "UnitMover.h"
#include "../../core/columnar/ColumnarBoundaryFlow.h"
#include "../../core/columnar/ColumnarIds.h"
#include "../../core/columnar/ColumnarLevel.h"
#include "../../core/IdVector.h"

#include <unordered_map>
#include <utility>

namespace infomap {

namespace {

  // The parent of each new module: the one that most of its flow had before. The first one on a tie.
  IdVector<int> parentsByFlow(const ColumnarStack& stack, int level, const ModulePieces& pieces, const IdVector<double>& pieceFlow, const IdVector<int>& newModule, int numNewModules)
  {
    IdVector<std::unordered_map<int, double>> flowOfParent(numNewModules);
    for (int piece = 0; piece < pieces.size(); ++piece)
      flowOfParent[newModule[piece]][stack.parent(level, pieces.module[piece])] += pieceFlow[piece];

    IdVector<int> parents(numNewModules, 0);
    for (int module = 0; module < numNewModules; ++module) {
      double mostFlow = -1.0;
      for (const auto& candidate : flowOfParent[module]) {
        if (candidate.second > mostFlow || (candidate.second == mostFlow && candidate.first < parents[module])) {
          mostFlow = candidate.second;
          parents[module] = candidate.first;
        }
      }
    }
    return parents;
  }

} // namespace

bool PieceMover::improve(HierarchyPartition& partition, int k, const ModulePieces& pieces) const
{
  ColumnarStack& stack = partition.stack;
  if (pieces.size() == stack.size(k + 1))
    return false; // Each module is one piece

  // The leaf nodes are in the codebooks of the modules, and modules in the index codebooks. Only
  // the lowest modules matter to the corrections that take part in moves.
  const bool areLeaves = k == 0;
  const auto unitFlow = areLeaves ? ColumnarBoundaryFlow::UnitFlow::visits : ColumnarBoundaryFlow::UnitFlow::enters;
  const ColumnarLevel units = m_scorer.problem().flow().aggregate(stack.level(k), pieces.pieceOfUnit, pieces.size(), unitFlow);
  if (areLeaves)
    m_mover.useGroups(units, pieces.pieceOfUnit);
  else
    m_mover.useModules(units);
  const IdVector<int>& module = m_mover.move(&pieces.module);
  m_mover.useLeaves();
  if (module == pieces.module)
    return false;

  const Renumbering newId(module, pieces.size());
  return editIfShorter(partition, m_scorer, [&](ColumnarStack& edited) {
    IdVector<int> newModule = newId.of(module, pieces.pieceOfUnit);
    if (k + 1 == edited.topLevel()) {
      edited.setModules(k, std::move(newModule), newId.size());
      return true;
    }
    IdVector<int> parents = parentsByFlow(edited, k + 1, pieces, units.flow, newId.of(module), newId.size());
    edited.setModules(k, std::move(newModule), newId.size(), std::move(parents));
    // A module above can have got or lost units, or have none left
    edited.reaggregateFrom(k + 1);
    return true;
  });
}

} // namespace infomap
