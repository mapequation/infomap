/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ModulePieces.h"
#include "ColumnarProblem.h"
#include "../../core/columnar/ColumnarLevel.h"
#include "../../core/columnar/ColumnarStack.h"

#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace infomap {

namespace {

  // Numbers pairs of numbers in the order they first appear
  class PairIds {
  public:
    int operator()(int a, int b)
    {
      const std::uint64_t key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(a)) << 32U) + static_cast<std::uint32_t>(b);
      return m_ids.emplace(key, static_cast<int>(m_ids.size())).first->second;
    }
    void reserve(std::size_t size) { m_ids.reserve(size); }

  private:
    std::unordered_map<std::uint64_t, int> m_ids;
  };

  IdVector<const IdVector<int>*> leafAttributes(const ColumnarProblem& problem)
  {
    IdVector<const IdVector<int>*> attributes;
    for (const auto& correction : problem.corrections())
      if (correction->participatesInModuleMoves() && correction->leafAttribute() != nullptr)
        attributes.push_back(correction->leafAttribute());
    return attributes;
  }

  // The module that each leaf node has most link flow to and from. On a tie with its own module it
  // is that, and on another tie the first one.
  IdVector<int> bestLinkedModules(const ColumnarStack& stack)
  {
    const ColumnarLevel& leaves = stack.level(0);
    IdVector<int> bestLinked(leaves.n);
    IdVector<double> flowTo(stack.size(1), 0.0); // Zero between the leaf nodes
    IdVector<int> linked; // The modules with flow
    for (int leaf = 0; leaf < leaves.n; ++leaf) {
      const auto add = [&](int neighbour, double flow) {
        const int module = stack.leafModule(neighbour);
        if (flowTo[module] == 0.0)
          linked.push_back(module);
        flowTo[module] += flow;
      };
      for (const auto k : rowPositions(leaves.outStart, leaf))
        add(leaves.outTarget[k], leaves.outFlow[k]);
      for (const auto k : rowPositions(leaves.inStart, leaf))
        add(leaves.inTarget[k], leaves.inFlow[k]);

      const int own = stack.leafModule(leaf);
      int best = own;
      double mostFlow = flowTo[own];
      for (const int module : linked) {
        if (flowTo[module] > mostFlow || (flowTo[module] == mostFlow && best != own && module < best)) {
          mostFlow = flowTo[module];
          best = module;
        }
      }
      bestLinked[leaf] = best;
      for (const int module : linked)
        flowTo[module] = 0.0;
      linked.clear();
    }
    return bestLinked;
  }

} // namespace

ModulePieces piecesWithSameLabel(const IdVector<int>& label, const IdVector<int>& moduleOfUnit, int numModules)
{
  PairIds pieceOf;
  pieceOf.reserve(static_cast<std::size_t>(numModules) * 2);
  ModulePieces pieces;
  pieces.pieceOfUnit.reserve(label.size());
  for (std::size_t unit = 0; unit < label.size(); ++unit) {
    const int piece = pieceOf(label[unit], moduleOfUnit[unit]);
    if (piece == pieces.size())
      pieces.add(moduleOfUnit[unit]);
    pieces.pieceOfUnit.push_back(piece);
  }
  return pieces;
}

ModulePieces piecesWithSameAttribute(const ColumnarStack& stack, const ColumnarProblem& problem)
{
  const IdVector<const IdVector<int>*> attributes = leafAttributes(problem);
  if (attributes.empty())
    return {};

  // A leaf node is in a group by its module, the module it is best linked to and each attribute
  const IdVector<int> bestLinked = bestLinkedModules(stack);
  const int numLeaves = stack.size(0);
  PairIds modulePairs;
  IdVector<PairIds> withAttribute(attributes.size());
  IdVector<int> groupOfLeaf(numLeaves, -1); // -1 if it is best linked to its own module
  IdVector<int> groupSize;
  for (int leaf = 0; leaf < numLeaves; ++leaf) {
    const int own = stack.leafModule(leaf);
    if (bestLinked[leaf] == own)
      continue;
    int group = modulePairs(own, bestLinked[leaf]);
    for (std::size_t i = 0; i < attributes.size(); ++i)
      group = withAttribute[i](group, (*attributes[i])[leaf]);
    if (group == static_cast<int>(groupSize.size()))
      groupSize.push_back(0);
    ++groupSize[group];
    groupOfLeaf[leaf] = group;
  }

  ModulePieces pieces;
  pieces.pieceOfUnit.resize(numLeaves);
  IdVector<int> pieceOfGroup(groupSize.size(), -1);
  IdVector<int> restOfModule(stack.size(1), -1);
  bool hasGroup = false;
  for (int leaf = 0; leaf < numLeaves; ++leaf) {
    const int group = groupOfLeaf[leaf];
    // The move of a leaf node alone has been looked at already
    const bool isInGroup = group >= 0 && groupSize[group] > 1;
    int& piece = isInGroup ? pieceOfGroup[group] : restOfModule[stack.leafModule(leaf)];
    if (piece < 0)
      piece = pieces.add(stack.leafModule(leaf));
    pieces.pieceOfUnit[leaf] = piece;
    hasGroup = hasGroup || isInGroup;
  }
  return hasGroup ? pieces : ModulePieces {};
}

} // namespace infomap
