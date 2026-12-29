/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "GroupMover.h"
#include "PhysicalNodeTable.h"

#include <algorithm>
#include <numeric>
#include <utility>

namespace infomap {

namespace {

  using infomath::plogp;

  double atLeastZero(double flow) { return std::max(flow, 0.0); }

  // The flow of a module, and what it adds to the codelength. In an undirected network the enter flow is
  // the exit flow, and two of these fit in a cache line.
  template <bool IsUndirected>
  struct Module {
    double exit = 0.0;
    double total = 0.0; // The exit flow and the use of all units, which is how often its codebook is used
    double enterTerm = 0.0; // plogp of the enter flow
    double codebookTerm = 0.0; // The codelength of its codebook but for the units in it

    double enter() const { return exit; }
    void setEnter(double) {}
  };

  template <>
  struct Module<false> {
    double exit = 0.0;
    double total = 0.0;
    double enterTerm = 0.0;
    double codebookTerm = 0.0;
    double enterFlow = 0.0;

    double enter() const { return enterFlow; }
    void setEnter(double flow) { enterFlow = flow; }
  };

  template <bool IsUndirected>
  class Mover {
  public:
    Mover(const FlowGraph& graph, IdVector<int>& moduleOf, const MoveOptions& options, SearchState& state)
        : m_graph(graph),
          m_moduleOf(moduleOf),
          m_options(options),
          m_state(state),
          m_parentOf(options.parents.parentOf),
          m_havePhysicalNodes(options.kind == UnitKind::nodes && graph.havePhysicalNodes()),
          m_modules(graph.n),
          m_numUnits(graph.n, 0),
          m_placeOf(graph.n, -1),
          m_mayMove(graph.n, 1),
          m_indexes(options.parents.numParents)
    {
      unsigned int maxLinks = 0;
      for (int unit = 0; unit < graph.n; ++unit)
        maxLinks = std::max(maxLinks, graph.firstLink[unit + 1] - graph.firstLink[unit]);
      // The own module, those with links to the unit, and an empty one
      const std::size_t maxCandidates = static_cast<std::size_t>(maxLinks) + 2;
      m_candidates.resize(maxCandidates);
      m_changes.resize(maxCandidates);
      initModules();
      initIndexes();
      if (m_havePhysicalNodes)
        m_physicalNodes.init(m_graph, m_moduleOf, m_parentOf, m_options.parents.numParents);
    }

    double run()
    {
      const int n = m_graph.n;
      IdVector<int> order(n);
      std::iota(order.begin(), order.end(), 0);
      for (int sweep = 0; sweep < m_options.maxSweeps && !order.empty(); ++sweep) {
        const double before = m_gain;
        visitAll(order);
        if (m_gain - before < m_options.minGainOfSweep)
          break;
        order.clear();
        for (int unit = 0; unit < n; ++unit) {
          if (m_mayMove[unit] != 0)
            order.push_back(unit);
        }
      }
      return m_gain;
    }

  private:
    struct Candidate {
      int module;
      double flow; // On the links between the unit and the module
    };

    // The index codebook of a parent
    struct Index {
      double use = 0.0;
      double term = 0.0; // plogp of the use
    };

    int parentOf(int unit) const { return m_parentOf == nullptr ? 0 : (*m_parentOf)[unit]; }
    int numUnitsOf(int unit) const { return m_options.kind == UnitKind::modules || m_graph.numUnits.empty() ? 1 : m_graph.numUnits[unit]; }
    bool isFree(int numUnits) const { return m_options.singlesAreFree && numUnits == 1; }

    void initModules()
    {
      for (int unit = 0; unit < m_graph.n; ++unit) {
        const int own = m_moduleOf[unit];
        double inside = 0.0;
        m_graph.forEachLink(unit, [&](int neighbour, double flow) { inside += m_moduleOf[neighbour] == own ? flow : 0.0; });
        inside *= 0.5; // Seen from both ends
        auto& module = m_modules[own];
        m_numUnits[own] += numUnitsOf(unit);
        module.exit += m_graph.exit[unit] - inside;
        module.total += m_graph.exit[unit] + m_graph.useOf(unit, m_options.kind) - inside;
        module.setEnter(module.enter() + m_graph.enterOf(unit) - inside);
      }
      for (int id = m_graph.n; id-- > 0;) {
        auto& module = m_modules[id];
        if (m_numUnits[id] == 0)
          m_empty.push_back(id);
        module.exit = atLeastZero(module.exit);
        module.setEnter(atLeastZero(module.enter()));
        updateTerms(id);
      }
    }

    void initIndexes()
    {
      const auto* exit = m_options.parents.exit;
      if (exit != nullptr) {
        for (int parent = 0; parent < m_options.parents.numParents; ++parent)
          m_indexes[parent].use = (*exit)[parent];
      }
      IdVector<char> isAdded(m_graph.n, 0);
      for (int unit = 0; unit < m_graph.n; ++unit) {
        const int module = m_moduleOf[unit];
        if (isAdded[module] == 0)
          m_indexes[parentOf(unit)].use += m_modules[module].enter();
        isAdded[module] = 1;
      }
      for (Index& index : m_indexes)
        index.term = plogp(index.use);
    }

    void updateTerms(int id)
    {
      auto& module = m_modules[id];
      const double exitTerm = plogp(module.exit);
      module.enterTerm = IsUndirected ? exitTerm : plogp(module.enter());
      module.codebookTerm = isFree(m_numUnits[id]) ? module.enterTerm : plogp(module.total) - exitTerm;
    }

    void visitAll(IdVector<int>& order)
    {
      const std::size_t size = order.size();
      for (std::size_t i = size; i > 1; --i)
        std::swap(order[i - 1], order[m_state.randomIndex(i)]);
      for (std::size_t i = 0; i < size; ++i) {
        if (i % 4096 == 0 && m_state.pollInterrupt)
          m_state.pollInterrupt();
        if (i + 16 < size) {
          m_graph.prefetchPlaceOfLinks(order[i + 16]);
          m_graph.prefetchLinks(order[i + 10]);
          m_graph.prefetchNeighbours(order[i + 4], m_moduleOf);
        }
        if (m_mayMove[order[i]] != 0)
          visit(order[i]);
      }
    }

    void visit(int unit)
    {
      m_mayMove[unit] = 0;
      const int own = m_moduleOf[unit];
      const int numLinked = findLinkedModules(unit, own);
      int numCandidates = numLinked;
      const int numUnits = numUnitsOf(unit);
      if (m_numUnits[own] > numUnits && !m_empty.empty())
        m_candidates[numCandidates++] = { m_empty.back(), 0.0 };
      if (numCandidates == 1)
        return;

      // What the own module loses is the same wherever the unit goes
      const double exit = m_graph.exit[unit];
      const double enter = m_graph.enterOf(unit);
      const double total = exit + m_graph.useOf(unit, m_options.kind);
      const double flowToOwn = m_candidates[0].flow;
      const auto& from = m_modules[own];
      const Index& index = m_indexes[parentOf(unit)];
      const double exitTerm = plogp(from.exit - exit + flowToOwn);
      const double enterTerm = IsUndirected ? exitTerm : plogp(from.enter() - enter + flowToOwn);
      const double codebookTerm = isFree(m_numUnits[own] - numUnits) ? enterTerm : plogp(from.total - total + flowToOwn) - exitTerm;
      const double changeOfLeaving = codebookTerm - from.codebookTerm - enterTerm + from.enterTerm - index.term
          + (m_havePhysicalNodes ? m_changes[0] : 0.0);

      double best = -1e-12;
      int bestPlace = 0;
      for (int i = 1; i < numCandidates; ++i) {
        const auto& to = m_modules[m_candidates[i].module];
        const double flow = m_candidates[i].flow;
        double change = changeOfLeaving + plogp(index.use + flowToOwn - flow);
        if (i < numLinked) {
          const double exitAfter = plogp(to.exit + exit - flow);
          const double enterAfter = IsUndirected ? exitAfter : plogp(to.enter() + enter - flow);
          change += plogp(to.total + total - flow) - exitAfter - to.codebookTerm - enterAfter + to.enterTerm;
          if (m_havePhysicalNodes)
            change += m_changes[i];
        } else if (!isFree(numUnits)) {
          change += plogp(total) - plogp(exit) - plogp(enter);
        }
        if (change < best) {
          best = change;
          bestPlace = i;
        }
      }
      if (bestPlace != 0) {
        m_gain -= best;
        move(unit, own, m_candidates[bestPlace], flowToOwn);
      }
    }

    // The own module is the first candidate, followed by the others that the unit has links to. Returns
    // how many they are. With physical nodes, m_changes gets what it gives to share their codewords.
    int findLinkedModules(int unit, int own)
    {
      int size = 1;
      m_candidates[0] = { own, 0.0 };
      m_placeOf[own] = 0;
      const int parent = parentOf(unit);
      m_graph.forEachLink(unit, [&](int neighbour, double flow) {
        if (m_parentOf != nullptr && (*m_parentOf)[neighbour] != parent)
          return;
        const int module = m_moduleOf[neighbour];
        int& place = m_placeOf[module];
        if (place == -1) {
          place = size;
          m_candidates[size++] = { module, flow };
          INFOMAP_PREFETCH(m_modules.data() + module);
        } else {
          m_candidates[place].flow += flow;
        }
      });
      if (m_havePhysicalNodes) {
        std::fill_n(m_changes.begin(), size, 0.0);
        m_physicalNodes.forEachShared(m_graph, unit, [&](const PhysicalNodeTable::Entry& entry, double flow) {
          const int place = m_placeOf[entry.module];
          if (place == 0)
            m_changes[0] += PhysicalNodeTable::changeOfLeaving(entry, flow);
          else if (place != -1)
            m_changes[place] += PhysicalNodeTable::changeOfJoining(entry, flow);
        });
      }
      for (int i = 0; i < size; ++i)
        m_placeOf[m_candidates[i].module] = -1;
      return size;
    }

    void move(int unit, int own, const Candidate& target, double flowToOwn)
    {
      const double exit = m_graph.exit[unit];
      const double enter = m_graph.enterOf(unit);
      const double total = exit + m_graph.useOf(unit, m_options.kind);
      auto& from = m_modules[own];
      auto& to = m_modules[target.module];
      from.exit = atLeastZero(from.exit - exit + flowToOwn);
      from.total = atLeastZero(from.total - total + flowToOwn);
      from.setEnter(atLeastZero(from.enter() - enter + flowToOwn));
      to.exit = atLeastZero(to.exit + exit - target.flow);
      to.total = atLeastZero(to.total + total - target.flow);
      to.setEnter(atLeastZero(to.enter() + enter - target.flow));

      if (m_numUnits[target.module] == 0)
        m_empty.pop_back();
      m_numUnits[target.module] += numUnitsOf(unit);
      m_numUnits[own] -= numUnitsOf(unit);
      if (m_numUnits[own] == 0) {
        from = {};
        m_empty.push_back(own);
      }
      updateTerms(own);
      updateTerms(target.module);
      const int parent = parentOf(unit);
      Index& index = m_indexes[parent];
      index.use += flowToOwn - target.flow;
      index.term = plogp(index.use);

      m_moduleOf[unit] = target.module;
      m_graph.forEachLink(unit, [&](int neighbour, double) {
        if (m_parentOf == nullptr || (*m_parentOf)[neighbour] == parent)
          m_mayMove[neighbour] = 1;
      });
      if (m_havePhysicalNodes)
        m_physicalNodes.move(m_graph, unit, own, target.module);
    }

    const FlowGraph& m_graph;
    IdVector<int>& m_moduleOf;
    const MoveOptions& m_options;
    SearchState& m_state;
    const IdVector<int>* m_parentOf;
    const bool m_havePhysicalNodes;

    IdVector<Module<IsUndirected>> m_modules;
    IdVector<int> m_numUnits; // In each module
    IdVector<int> m_empty; // The modules without units
    IdVector<int> m_placeOf; // Of each module among the candidates, or -1
    IdVector<char> m_mayMove; // Whether something has changed since the last visit to the unit
    IdVector<Index> m_indexes; // Of each parent
    PhysicalNodeTable m_physicalNodes;

    // For the unit that is visited
    IdVector<Candidate> m_candidates;
    IdVector<double> m_changes;
    double m_gain = 0.0;
  };

} // namespace

double moveUnits(const FlowGraph& graph, UnitModules& modules, const MoveOptions& options, SearchState& state)
{
  const double gain = graph.isUndirected() ? Mover<true>(graph, modules.moduleOf, options, state).run()
                                           : Mover<false>(graph, modules.moduleOf, options, state).run();
  const Renumbering renumbering(modules.moduleOf, graph.n);
  modules.moduleOf = renumbering.of(modules.moduleOf);
  modules.numModules = renumbering.size();
  return gain;
}

UnitModules singleModules(int numUnits)
{
  UnitModules modules;
  modules.moduleOf.resize(numUnits);
  std::iota(modules.moduleOf.begin(), modules.moduleOf.end(), 0);
  modules.numModules = numUnits;
  return modules;
}

} // namespace infomap
