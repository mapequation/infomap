/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "GroupTuning.h"
#include "PhysicalNodeTable.h"
#include "../BranchTuner.h"
#include "../../objective/ColumnarCorrection.h"

#include <cstddef>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  class LinksOfNodes {
  public:
    explicit LinksOfNodes(const FlowGraph& nodes) : m_nodes(&nodes) {}

    template <typename F>
    void operator()(int node, const F& f) const
    {
      m_nodes->forEachLink(node, [&](int neighbour, double flow) { f(neighbour, flow); });
    }

  private:
    const FlowGraph* m_nodes;
  };

  // What the state nodes of a physical node save by sharing its codeword in a module
  class SharedCodewords final : public ColumnarCorrection {
  public:
    explicit SharedCodewords(const FlowGraph& nodes) : m_nodes(nodes) {}

    double termOf(const ColumnarStack& /*stack*/, StackBreakdown* /*breakdown*/) const override { return 0.0; }
    bool participatesInMoveLoop() const override { return true; }

    double initMoveLoop(const IdVector<int>& moduleOf, int /*numModules*/) override
    {
      m_physicalNodes.init(m_nodes, moduleOf, nullptr, 1);
      return 0.0;
    }

    void moveDeltas(int unit, int ownModule, const MoveCandidates& candidates, const IdVector<int>& /*moduleOf*/, VisitCache& /*cache*/, double* deltas) const override
    {
      const auto& list = candidates.list();
      for (std::size_t i = 0; i < list.size(); ++i)
        deltas[i] = 0.0;
      double leaving = 0.0;
      m_physicalNodes.forEachShared(m_nodes, unit, [&](const PhysicalNodeTable::Entry& entry, double flow) {
        if (entry.module == ownModule) {
          leaving += PhysicalNodeTable::changeOfLeaving(entry, flow);
          return;
        }
        const int place = candidates.find(entry.module);
        if (place != -1)
          deltas[place] += PhysicalNodeTable::changeOfJoining(entry, flow);
      });
      for (std::size_t i = 0; i < list.size(); ++i)
        deltas[i] = list[i].module == ownModule ? 0.0 : deltas[i] + leaving;
    }

    void applyMove(int unit, int from, int to) override { m_physicalNodes.move(m_nodes, unit, from, to); }

  private:
    const FlowGraph& m_nodes;
    PhysicalNodeTable m_physicalNodes;
  };

  using Tuner = BranchTuner<LinksOfNodes>;

  IdVector<Tuner::Level> levelsOf(const GroupHierarchy& hierarchy)
  {
    IdVector<Tuner::Level> levels(hierarchy.topLevel() + 1);
    for (int k = 0; k <= hierarchy.topLevel(); ++k) {
      const FlowGraph& graph = hierarchy.level(k);
      levels[k].units.reserve(graph.n);
      for (int unit = 0; unit < graph.n; ++unit)
        levels[k].units.emplace_back(graph.exit[unit], graph.enterOf(unit), graph.useOf(unit, GroupHierarchy::kindOf(k)));
      if (k < hierarchy.topLevel())
        levels[k].module = hierarchy.moduleOf(k);
    }
    return levels;
  }

} // namespace

void tuneUnits(GroupHierarchy& hierarchy, double minGainOfSweep, SearchState& state)
{
  BranchTunerOptions options;
  options.minGainOfSweep = minGainOfSweep;
  options.leavesOutSingles = true;
  options.randomIndex = [&](std::size_t size) { return state.randomIndex(size); };
  options.pollInterrupt = [&] {
    if (state.pollInterrupt)
      state.pollInterrupt();
  };
  Tuner tuner(levelsOf(hierarchy), LinksOfNodes(hierarchy.level(0)), std::move(options));

  SharedCodewords sharedCodewords(hierarchy.level(0));
  IdVector<ColumnarCorrection*> corrections;
  if (hierarchy.level(0).havePhysicalNodes())
    corrections.push_back(&sharedCodewords);
  tuner.tuneLeaves(std::move(corrections));
  tuner.tuneModules();

  std::vector<IdVector<int>> moduleOf;
  moduleOf.reserve(static_cast<std::size_t>(hierarchy.topLevel()));
  for (int k = 0; k < hierarchy.topLevel(); ++k)
    moduleOf.push_back(tuner.levels()[k].module);
  hierarchy.setAllModules(std::move(moduleOf));
}

} // namespace infomap
