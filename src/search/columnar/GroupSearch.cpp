/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "GroupSearch.h"
#include "GroupHierarchy.h"
#include "GroupMover.h"
#include "GroupTuning.h"
#include "ModuleRenewal.h"

#include <algorithm>
#include <utility>

namespace infomap {

namespace {

  constexpr double minImprovement = 1e-10;

  // What a round has to gain, as a share of the codelength, for there to be another one
  constexpr double minRelativeGainOfRound = 1e-3;

  // Longer flow on all links for as long as this exists, as if the walker took more steps between each
  // codeword. The best modules are then larger.
  class LongerSteps {
  public:
    LongerSteps(FlowGraph& graph, double numSteps)
        : m_graph(graph), m_linkFlow(graph.linkFlow), m_exit(graph.exit), m_enter(graph.enter), m_sameLinkFlow(graph.sameLinkFlow)
    {
      for (float& flow : graph.linkFlow)
        flow *= static_cast<float>(numSteps);
      for (double& flow : graph.exit)
        flow *= numSteps;
      for (double& flow : graph.enter)
        flow *= numSteps;
      graph.sameLinkFlow *= numSteps;
    }
    ~LongerSteps()
    {
      m_graph.linkFlow.swap(m_linkFlow);
      m_graph.exit.swap(m_exit);
      m_graph.enter.swap(m_enter);
      m_graph.sameLinkFlow = m_sameLinkFlow;
    }
    LongerSteps(const LongerSteps&) = delete;
    LongerSteps& operator=(const LongerSteps&) = delete;

  private:
    FlowGraph& m_graph;
    IdVector<float> m_linkFlow;
    IdVector<double> m_exit;
    IdVector<double> m_enter;
    double m_sameLinkFlow;
  };

  class Search {
  public:
    explicit Search(SearchState& state) : m_state(state) {}

    // Both put the nodes in the order of their modules, and return the old number of each
    IdVector<int> findTwoLevels(GroupHierarchy& hierarchy);
    IdVector<int> findManyLevels(GroupHierarchy& hierarchy);

    // Add the levels above the top modules that make the codelength the shortest
    void addLevels(GroupHierarchy& hierarchy);

  private:
    // Search on small groups of the nodes, and then put the nodes in the place of them
    template <typename SearchOnGroups>
    IdVector<int> startFromGroups(GroupHierarchy& hierarchy, const SearchOnGroups& search);

    void findFlatModules(GroupHierarchy& hierarchy);
    void moveNodes(GroupHierarchy& hierarchy, double minGainOfSweep);
    double regroup(GroupHierarchy& hierarchy, int maxPasses);

    bool growFromThreeStarts(GroupHierarchy& hierarchy);
    void growFrom(GroupHierarchy& hierarchy, UnitModules firstModules);
    bool addLevel(GroupHierarchy& hierarchy, UnitModules modules);

    SearchState& m_state;
  };

  // ===================================================
  // Two levels
  // ===================================================

  void Search::findFlatModules(GroupHierarchy& hierarchy)
  {
    hierarchy.setModules(0, findModules(hierarchy.level(0), {}, m_state));
    moveNodes(hierarchy, 1e-3);
    for (const int maxPasses : { 1, 100, 1, 100, 1 }) {
      if (regroup(hierarchy, maxPasses) < minRelativeGainOfRound * hierarchy.codelength())
        break;
    }
  }

  void Search::moveNodes(GroupHierarchy& hierarchy, double minGainOfSweep)
  {
    MoveOptions options;
    options.maxSweeps = 10;
    options.minGainOfSweep = minGainOfSweep;
    UnitModules modules { hierarchy.moduleOf(0), hierarchy.level(1).n };
    moveUnits(hierarchy.level(0), modules, options, m_state);
    hierarchy.setModules(0, std::move(modules));
  }

  // Split the modules into parts, and move the parts between the modules. More passes make larger parts.
  // Returns how much shorter the codelength gets.
  double Search::regroup(GroupHierarchy& hierarchy, int maxPasses)
  {
    const FlowGraph& nodes = hierarchy.level(0);
    const IdVector<int>& moduleOf = hierarchy.moduleOf(0);
    const double before = hierarchy.codelength();
    MoveOptions options;
    options.parents = { &moduleOf, &hierarchy.level(1).exit, hierarchy.level(1).n };
    if (maxPasses == 1)
      options.maxSweeps = 2;
    const UnitModules parts = findModules(nodes, options, m_state, maxPasses);

    UnitModules moduleOfPart;
    moduleOfPart.moduleOf.resize(parts.numModules);
    for (std::size_t node = 0; node < moduleOf.size(); ++node)
      moduleOfPart.moduleOf[parts.moduleOf[node]] = moduleOf[node];
    moveUnits(aggregate(nodes, UnitKind::nodes, parts), moduleOfPart, {}, m_state);
    hierarchy.setModules(0, { valuesAt(moduleOfPart.moduleOf, parts.moduleOf), moduleOfPart.numModules });
    return before - hierarchy.codelength();
  }

  // ===================================================
  // More levels
  // ===================================================

  bool Search::addLevel(GroupHierarchy& hierarchy, UnitModules modules)
  {
    const int top = hierarchy.topLevel();
    if (modules.numModules <= 1 || modules.numModules == hierarchy.level(top).n)
      return false;
    const double before = hierarchy.codelengthFrom(top + 1);
    hierarchy.setModules(top, std::move(modules));
    if (hierarchy.codelengthFrom(top + 1) <= before - minImprovement)
      return true;
    hierarchy.takeLevelsAbove(top);
    return false;
  }

  void Search::growFrom(GroupHierarchy& hierarchy, UnitModules firstModules)
  {
    // The single modules are not free here. That gives larger modules, and fewer levels.
    MoveOptions options;
    options.kind = UnitKind::modules;
    bool isAdded = addLevel(hierarchy, std::move(firstModules));
    while (isAdded && hierarchy.level(hierarchy.topLevel()).n > 1)
      isAdded = addLevel(hierarchy, findModules(hierarchy.level(hierarchy.topLevel()), options, m_state));
  }

  // The first level can have modules of three sizes, and the best is kept
  void Search::addLevels(GroupHierarchy& hierarchy)
  {
    const int top = hierarchy.topLevel();
    if (hierarchy.level(top).n <= 1)
      return;
    MoveOptions options;
    options.kind = UnitKind::modules;
    std::vector<UnitModules> starts;
    UnitModules last = findModules(hierarchy.level(top), options, m_state, 100, &starts);
    if (starts.empty() || starts.back().numModules != last.numModules)
      starts.push_back(std::move(last));

    GroupHierarchy::UpperLevels best;
    double shortest = hierarchy.codelengthFrom(top + 1);
    for (UnitModules& start : starts) {
      growFrom(hierarchy, std::move(start));
      const double codelength = hierarchy.codelengthFrom(top + 1);
      auto levels = hierarchy.takeLevelsAbove(top);
      if (codelength < shortest) {
        shortest = codelength;
        best = std::move(levels);
      }
    }
    hierarchy.addLevels(std::move(best));
  }

  // Returns whether there is more to find than by moving units one by one, as there are modules of nodes
  // right below other modules
  bool Search::growFromThreeStarts(GroupHierarchy& hierarchy)
  {
    const int n = hierarchy.level(0).n;
    const auto grow = [&](GroupHierarchy& levels) {
      addLevels(levels);
      levels.joinModules();
      tuneUnits(levels, 1e-3, m_state);
      levels.dissolveModules();
    };
    const auto growAnother = [&](const UnitModules* modules) {
      const double codelength = hierarchy.codelength();
      GroupHierarchy other(std::move(hierarchy.nodes()));
      other.setModules(0, singleModules(n));
      if (modules != nullptr)
        other.setModules(1, *modules);
      grow(other);
      if (other.codelength() <= codelength)
        hierarchy = std::move(other);
      else
        hierarchy.nodes() = std::move(other.nodes());
    };

    // From the best modules without levels between them
    UnitModules modules = findModules(hierarchy.level(0), {}, m_state);
    hierarchy.setModules(0, singleModules(n));
    hierarchy.setModules(1, std::move(modules));
    grow(hierarchy);
    const bool haveInnerModules = hierarchy.topLevel() > 1 && hierarchy.level(1).n > 1.03 * hierarchy.level(2).n;

    // From the units themselves. In a network with large and weak groups the levels above the units have
    // those groups, where the modules without levels between them stop at small parts of them.
    growAnother(nullptr);

    // From larger modules than the best ones
    {
      const LongerSteps longerSteps(hierarchy.nodes(), 1.5);
      modules = findModules(hierarchy.level(0), {}, m_state);
    }
    growAnother(&modules);
    return haveInnerModules;
  }

  // ===================================================
  // The search
  // ===================================================

  template <typename SearchOnGroups>
  IdVector<int> Search::startFromGroups(GroupHierarchy& hierarchy, const SearchOnGroups& search)
  {
    MoveOptions options;
    options.maxSweeps = 3;
    const UnitModules groups = findModules(hierarchy.level(0), options, m_state, 1);
    FlowGraph units = aggregate(hierarchy.level(0), UnitKind::nodes, groups);
    units.numUnits.clear(); // Each group is one unit
    GroupHierarchy ofGroups(std::move(units));
    search(ofGroups);
    auto levels = ofGroups.takeLevelsAbove(0);
    levels.moduleOf.front() = valuesAt(levels.moduleOf.front(), groups.moduleOf);
    hierarchy.addLevels(std::move(levels));
    return hierarchy.sortByPath();
  }

  IdVector<int> Search::findTwoLevels(GroupHierarchy& hierarchy)
  {
    const auto order = startFromGroups(hierarchy, [&](GroupHierarchy& groups) { findFlatModules(groups); });
    moveNodes(hierarchy, 1e-4);
    for (const int maxPasses : { 1, 100 }) {
      const double gain = regroup(hierarchy, maxPasses);
      tuneUnits(hierarchy, 1e-4, m_state);
      if (gain < minRelativeGainOfRound * hierarchy.codelength())
        break;
    }
    return order;
  }

  IdVector<int> Search::findManyLevels(GroupHierarchy& hierarchy)
  {
    const auto finishRound = [&] {
      tuneUnits(hierarchy, 1e-4, m_state);
      hierarchy.joinModules();
      hierarchy.dissolveModules();
    };
    bool haveInnerModules = false;
    const auto order = startFromGroups(hierarchy, [&](GroupHierarchy& groups) {
      haveInnerModules = growFromThreeStarts(groups);
      ModuleRenewal().renew(groups, haveInnerModules ? 0 : 1, m_state);
      if (haveInnerModules) {
        groups.joinModules();
        groups.dissolveModules();
      }
    });
    finishRound();

    constexpr int maxRounds = 5;
    ModuleRenewal renewal;
    double before = hierarchy.codelength();
    for (int round = 0; round < maxRounds; ++round) {
      renewal.renew(hierarchy, haveInnerModules || round > 0 ? 0 : 1, m_state);
      finishRound();
      const double after = hierarchy.codelength();
      if (before - after < minRelativeGainOfRound * after)
        break;
      before = after;
    }
    hierarchy.dissolveModules(GroupHierarchy::LoneModules::dissolve);
    return order;
  }

  ModuleHierarchy modulesOf(const GroupHierarchy& hierarchy, const IdVector<int>& oldNumberOf)
  {
    ModuleHierarchy result;
    result.codelength = hierarchy.codelength();
    for (int k = 0; k < hierarchy.topLevel(); ++k)
      result.moduleOf.push_back(hierarchy.moduleOf(k));
    for (std::size_t node = 0; node < oldNumberOf.size(); ++node)
      result.moduleOf.front()[oldNumberOf[node]] = hierarchy.moduleOf(0)[node];
    return result;
  }

} // namespace

ModuleHierarchy searchGroups(FlowGraph nodes, const GroupSearchOptions& options)
{
  SearchState state { std::mt19937_64(options.seed), options.pollInterrupt };
  Search search(state);

  // In a small network there is time for one more way: two levels first, and then the levels above them
  constexpr int maxNodesOfSmallNetwork = 5000;
  ModuleHierarchy other;
  const bool isSmall = nodes.n <= maxNodesOfSmallNetwork;
  if (!options.twoLevel && isSmall) {
    GroupHierarchy hierarchy { FlowGraph(nodes) };
    const auto order = search.findTwoLevels(hierarchy);
    search.addLevels(hierarchy);
    tuneUnits(hierarchy, 1e-4, state);
    hierarchy.joinModules();
    hierarchy.dissolveModules(GroupHierarchy::LoneModules::dissolve);
    other = modulesOf(hierarchy, order);
  }

  GroupHierarchy hierarchy(std::move(nodes));
  const auto order = options.twoLevel ? search.findTwoLevels(hierarchy) : search.findManyLevels(hierarchy);
  ModuleHierarchy found = modulesOf(hierarchy, order);
  return !other.moduleOf.empty() && other.codelength < found.codelength ? std::move(other) : std::move(found);
}

} // namespace infomap
