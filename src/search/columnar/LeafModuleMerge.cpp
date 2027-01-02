/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "LeafModuleMerge.h"
#include "ColumnarProblem.h"
#include "LeafPartition.h"
#include "../../core/columnar/ColumnarIds.h"
#include "../../core/columnar/ColumnarLevel.h"
#include "../../core/columnar/ColumnarStack.h"
#include "../../core/columnar/ColumnarTeleportSums.h"
#include "../../core/IdVector.h"
#include "../../objective/columnar/ColumnarCorrection.h"
#include "../../utils/infomath.h"

#include <numeric>
#include <utility>

namespace infomap {

using infomath::plogp;

namespace {

  // The lowest modules of a stack while they are merged. A module that is merged into another one
  // keeps its number, which then leads to the other one.
  class LeafModuleMerge {
  public:
    LeafModuleMerge(const ColumnarStack& stack, const ColumnarProblem& problem, IdVector<ColumnarCorrection*> corrections);

    // Returns whether any were merged
    bool run();

    // The partition with what is left of the modules
    void applyTo(ColumnarStack& stack);

  private:
    // The flow between two modules, in both directions
    struct Neighbour {
      int module;
      double flow;
    };
    struct Merge {
      int into = -1;
      double change = -minImprovement; // Of the codelength
      double flow = 0.0; // Between the modules
    };

    void gatherNeighbours(const ColumnarLevel& modules);
    IdVector<Neighbour>& currentNeighbours(int module);
    int current(int module);

    Merge bestMerge(int module);
    double mapEquationChange(int from, int into, double flowBetween) const;
    void merge(int from, const Merge& merge);

    IdVector<ColumnarCorrection*> m_corrections;
    int m_numModules;
    IdVector<double> m_flow, m_enter, m_exit;
    TeleportSums m_teleportation;
    IdVector<int> m_parent; // All 0 if the modules are the top ones, for the root
    IdVector<double> m_parentUse; // How often the index codebook of each parent is used

    IdVector<IdVector<Neighbour>> m_neighbours;
    IdVector<int> m_placeInList; // For currentNeighbours(). From 1, and 0 for all between the calls.
    IdVector<int> m_mergedInto; // The number of the module itself if it is left

    // Whether the module or a neighbour has changed since the module was found to have no merge that
    // pays. If not, it still has none: a merge elsewhere matters only through the use of the index
    // codebook, which falls, and through the number of modules if one is preferred. Both make other
    // merges cost more.
    IdVector<char> m_isChanged;
  };

  LeafModuleMerge::LeafModuleMerge(const ColumnarStack& stack, const ColumnarProblem& problem, IdVector<ColumnarCorrection*> corrections)
      : m_corrections(std::move(corrections)),
        m_numModules(stack.size(1)),
        m_flow(stack.level(1).flow),
        m_enter(stack.level(1).enter),
        m_exit(stack.level(1).exit),
        m_parent(stack.numLevels() > 2 ? stack.assign(1) : IdVector<int>(m_numModules, 0)),
        // Nothing leaves the root
        m_parentUse(stack.numLevels() > 2 ? stack.level(2).exit : IdVector<double>(1, 0.0)),
        m_neighbours(m_numModules),
        m_placeInList(m_numModules, 0),
        m_mergedInto(m_numModules),
        m_isChanged(m_numModules, 1)
  {
    for (ColumnarCorrection* correction : m_corrections) {
      correction->initMoveLoop(stack.assign(0), m_numModules);
      correction->prepareMerges(stack.assign(0), m_numModules);
    }
    m_teleportation.reset(problem.flow(), stack.level(1));
    for (int module = 0; module < m_numModules; ++module)
      m_parentUse[m_parent[module]] += m_enter[module];
    std::iota(m_mergedInto.begin(), m_mergedInto.end(), 0);
    gatherNeighbours(stack.level(1));
  }

  // Links between parents are left out, as only modules of the same parent merge
  void LeafModuleMerge::gatherNeighbours(const ColumnarLevel& modules)
  {
    for (int module = 0; module < m_numModules; ++module)
      for (const auto k : rowPositions(modules.outStart, module)) {
        const int target = modules.outTarget[k];
        if (target == module || m_parent[target] != m_parent[module])
          continue;
        m_neighbours[module].push_back({ target, modules.outFlow[k] });
        m_neighbours[target].push_back({ module, modules.outFlow[k] });
      }
  }

  // The neighbours of a module, each once. The list can have modules that have been merged since, and
  // the same one several times, so it is put in order first.
  IdVector<LeafModuleMerge::Neighbour>& LeafModuleMerge::currentNeighbours(int module)
  {
    IdVector<Neighbour>& list = m_neighbours[module];
    int size = 0;
    for (const Neighbour neighbour : list) {
      const int other = current(neighbour.module);
      if (other == module)
        continue;
      if (m_placeInList[other] == 0) {
        list[size] = { other, neighbour.flow };
        m_placeInList[other] = ++size;
      } else {
        list[m_placeInList[other] - 1].flow += neighbour.flow;
      }
    }
    list.resize(size);
    for (const Neighbour& neighbour : list)
      m_placeInList[neighbour.module] = 0;
    return list;
  }

  // The module that this one is a part of now
  int LeafModuleMerge::current(int module)
  {
    while (m_mergedInto[module] != module) {
      m_mergedInto[module] = m_mergedInto[m_mergedInto[module]];
      module = m_mergedInto[module];
    }
    return module;
  }

  bool LeafModuleMerge::run()
  {
    bool isAnyMerged = false;
    for (bool isMerged = true; isMerged;) {
      isMerged = false;
      for (int module = 0; module < m_numModules; ++module) {
        if (m_mergedInto[module] != module || !m_isChanged[module])
          continue;
        m_isChanged[module] = 0;
        const Merge best = bestMerge(module);
        if (best.into < 0)
          continue;
        merge(module, best);
        isMerged = isAnyMerged = true;
      }
    }
    return isAnyMerged;
  }

  LeafModuleMerge::Merge LeafModuleMerge::bestMerge(int module)
  {
    Merge best;
    for (const Neighbour& neighbour : currentNeighbours(module)) {
      const double flowBetween = neighbour.flow + m_teleportation.betweenModules(module, neighbour.module);
      double change = mapEquationChange(module, neighbour.module, flowBetween);
      // Most merges cost more than any correction can give back
      double lowerBound = change;
      for (const ColumnarCorrection* correction : m_corrections)
        lowerBound += correction->mergeDeltaLowerBound(module, neighbour.module);
      if (lowerBound >= best.change)
        continue;
      for (const ColumnarCorrection* correction : m_corrections)
        change += correction->mergeDelta(module, neighbour.module);
      if (change < best.change)
        best = { neighbour.module, change, flowBetween };
    }
    return best;
  }

  // The flow between the modules no longer enters or leaves a module, and the index codebook of the
  // parent is used less by it. The terms of the leaf nodes are the same before and after.
  double LeafModuleMerge::mapEquationChange(int from, int into, double flowBetween) const
  {
    const double exit = m_exit[from] + m_exit[into] - flowBetween;
    const double enter = m_enter[from] + m_enter[into] - flowBetween;
    const double flow = m_flow[from] + m_flow[into];
    const double ofModules = (plogp(flow + exit) - plogp(m_flow[from] + m_exit[from]) - plogp(m_flow[into] + m_exit[into]))
        - (plogp(exit) - plogp(m_exit[from]) - plogp(m_exit[into]));
    const double parentUse = m_parentUse[m_parent[into]];
    const double ofParent = (plogp(parentUse - flowBetween) - plogp(parentUse))
        - (plogp(enter) - plogp(m_enter[from]) - plogp(m_enter[into]));
    return ofModules + ofParent;
  }

  void LeafModuleMerge::merge(int from, const Merge& merge)
  {
    const int into = merge.into;
    m_flow[into] += m_flow[from];
    m_exit[into] = m_exit[from] + m_exit[into] - merge.flow;
    m_enter[into] = m_enter[from] + m_enter[into] - merge.flow;
    m_parentUse[m_parent[into]] -= merge.flow;
    m_teleportation.merge(from, into);
    for (ColumnarCorrection* correction : m_corrections)
      correction->applyMerge(from, into);

    m_mergedInto[from] = into;
    m_neighbours[into].insert(m_neighbours[into].end(), m_neighbours[from].begin(), m_neighbours[from].end());
    IdVector<Neighbour>().swap(m_neighbours[from]);
    m_isChanged[into] = 1;
    for (const Neighbour& neighbour : currentNeighbours(into))
      m_isChanged[neighbour.module] = 1;
  }

  void LeafModuleMerge::applyTo(ColumnarStack& stack)
  {
    IdVector<int> moduleLeft(m_numModules); // Of each old module
    IdVector<int> newId(m_numModules, -1);
    IdVector<int> newParent;
    for (int module = 0; module < m_numModules; ++module) {
      moduleLeft[module] = current(module);
      if (moduleLeft[module] == module) {
        newId[module] = static_cast<int>(newParent.size());
        newParent.push_back(m_parent[module]);
      }
    }
    const int numLeft = static_cast<int>(newParent.size());
    IdVector<int> newModule = valuesAt(valuesAt(newId, moduleLeft), stack.assign(0));
    if (stack.numLevels() > 2)
      stack.setModules(0, std::move(newModule), numLeft, std::move(newParent));
    else
      stack.setModules(0, std::move(newModule), numLeft);
  }

} // namespace

bool mergeLeafModules(ColumnarStack& stack, const ColumnarProblem& problem, bool isGivenPartition)
{
  if (!stack.hasModules())
    return false;
  const bool areTopModules = stack.numLevels() == 2;
  IdVector<ColumnarCorrection*> corrections;
  for (const auto& correction : problem.corrections())
    if (correction->inMoveLoop(areTopModules))
      corrections.push_back(correction.get());
  if (corrections.empty() && !isGivenPartition)
    return false;

  LeafModuleMerge merge(stack, problem, std::move(corrections));
  if (!merge.run())
    return false;
  merge.applyTo(stack);
  return true;
}

} // namespace infomap
