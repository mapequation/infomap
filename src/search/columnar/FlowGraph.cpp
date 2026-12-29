/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowGraph.h"
#include "../../core/ColumnarLevel.h"

#include <algorithm>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace infomap {

namespace {

  constexpr std::size_t maxNumLinks = std::numeric_limits<unsigned int>::max();

  void addLinks(FlowGraph& graph, const ColumnarLevel& leaves)
  {
    const std::size_t numEnds = 2 * leaves.outTarget.size();
    if (numEnds > maxNumLinks)
      throw std::length_error("The network has too many links for this search, use --columnar-classic");

    graph.firstLink.assign(static_cast<std::size_t>(graph.n) + 1, 0);
    for (int unit = 0; unit < graph.n; ++unit)
      graph.firstLink[unit + 1] = static_cast<unsigned int>(leaves.outStart[unit + 1] - leaves.outStart[unit]);
    for (const int target : leaves.outTarget)
      ++graph.firstLink[target + 1];
    std::partial_sum(graph.firstLink.begin(), graph.firstLink.end(), graph.firstLink.begin());

    const auto& flows = leaves.outFlow;
    const bool haveSameFlow = std::all_of(flows.begin(), flows.end(), [&](double flow) { return static_cast<float>(flow) == static_cast<float>(flows.front()); });
    if (haveSameFlow && !flows.empty())
      graph.sameLinkFlow = flows.front();
    else
      graph.linkFlow.resize(numEnds);
    graph.neighbour.resize(numEnds);

    IdVector<unsigned int> next(graph.firstLink.begin(), graph.firstLink.end() - 1);
    const auto add = [&](int unit, int neighbour, double flow) {
      const unsigned int link = next[unit]++;
      graph.neighbour[link] = neighbour;
      if (!haveSameFlow)
        graph.linkFlow[link] = static_cast<float>(flow);
    };
    for (int source = 0; source < graph.n; ++source) {
      for (int link = leaves.outStart[source]; link < leaves.outStart[source + 1]; ++link) {
        add(source, leaves.outTarget[link], flows[link]);
        add(leaves.outTarget[link], source, flows[link]);
      }
    }
  }

  // Half of `inside`, as a link inside a module is seen from both of its ends
  void removeFlowInside(FlowGraph& modules, int module, double inside)
  {
    modules.exit[module] = std::max(0.0, modules.exit[module] - 0.5 * inside);
    if (!modules.isUndirected())
      modules.enter[module] = std::max(0.0, modules.enter[module] - 0.5 * inside);
  }

  void removeFlowInside(FlowGraph& modules, const FlowGraph& graph, const IdVector<int>& moduleOf)
  {
    IdVector<double> inside(modules.n, 0.0);
    for (int unit = 0; unit < graph.n; ++unit) {
      double sum = 0.0;
      graph.forEachLink(unit, [&](int neighbour, double flow) { sum += moduleOf[neighbour] == moduleOf[unit] ? flow : 0.0; });
      inside[moduleOf[unit]] += sum;
    }
    for (int module = 0; module < modules.n; ++module)
      removeFlowInside(modules, module, inside[module]);
  }

  void addLinksBetweenModules(FlowGraph& modules, const FlowGraph& graph, const IdVector<int>& moduleOf, const Groups& units, const IdVector<int>* parentOf)
  {
    // There are no more links than in the graph. The part of the memory that is not written to takes
    // no place, so it is not worth a copy to give it back.
    modules.firstLink.reserve(modules.n + 1);
    modules.neighbour.reserve(graph.neighbour.size());
    modules.linkFlow.reserve(graph.neighbour.size());
    modules.firstLink.push_back(0);

    const int* const lastUnit = units.units().data() + units.units().size();
    IdVector<double> flowTo; // From the module at hand, for each of its links
    IdVector<int> placeOf(modules.n, -1);
    for (int module = 0; module < modules.n; ++module) {
      flowTo.clear();
      double inside = 0.0;
      const auto unitsOfModule = units[module];
      for (const int* unit = unitsOfModule.begin(); unit != unitsOfModule.end(); ++unit) {
        if (lastUnit - unit > 16) {
          graph.prefetchPlaceOfLinks(unit[16]);
          graph.prefetchLinks(unit[8]);
          graph.prefetchNeighbours(unit[3], moduleOf);
        }
        graph.forEachLink(*unit, [&](int neighbour, double flow) {
          if (parentOf != nullptr && (*parentOf)[neighbour] != (*parentOf)[*unit])
            return;
          const int other = moduleOf[neighbour];
          if (other == module) {
            inside += flow;
            return;
          }
          int& place = placeOf[other];
          if (place == -1) {
            place = static_cast<int>(flowTo.size());
            modules.neighbour.push_back(other);
            flowTo.push_back(flow);
          } else {
            flowTo[place] += flow;
          }
        });
      }
      for (std::size_t link = modules.firstLink.back(); link < modules.neighbour.size(); ++link)
        placeOf[modules.neighbour[link]] = -1;
      for (const double flow : flowTo)
        modules.linkFlow.push_back(static_cast<float>(flow));
      modules.firstLink.push_back(static_cast<unsigned int>(modules.neighbour.size()));
      removeFlowInside(modules, module, inside);
    }
  }

  void addPhysicalNodes(FlowGraph& modules, const FlowGraph& graph, const Groups& units)
  {
    modules.numPhysicalNodes = graph.numPhysicalNodes;
    modules.firstPartOf.reserve(modules.n + 1);
    modules.codewordTerm.reserve(modules.n);
    IdVector<int> placeOf(graph.numPhysicalNodes, -1);
    for (int module = 0; module < modules.n; ++module) {
      const int first = static_cast<int>(modules.physicalNode.size());
      modules.firstPartOf.push_back(first);
      for (const int unit : units[module]) {
        for (int part = graph.firstPart(unit); part < graph.firstPart(unit + 1); ++part) {
          int& place = placeOf[graph.physicalNode[part]];
          if (place == -1) {
            place = static_cast<int>(modules.physicalNode.size());
            modules.physicalNode.push_back(graph.physicalNode[part]);
            modules.partFlow.push_back(graph.flowOfPart(part));
          } else {
            modules.partFlow[place] += graph.flowOfPart(part);
          }
        }
      }
      double term = 0.0;
      for (int part = first; part < static_cast<int>(modules.physicalNode.size()); ++part) {
        placeOf[modules.physicalNode[part]] = -1;
        term -= infomath::plogp(modules.partFlow[part]);
      }
      modules.codewordTerm.push_back(term);
    }
    modules.firstPartOf.push_back(static_cast<int>(modules.physicalNode.size()));
  }

  template <typename T>
  void reorderValues(IdVector<T>& values, const IdVector<int>& order)
  {
    if (!values.empty())
      values = valuesAt(values, order);
  }

  // The rows in the new order, and what is in them with convert()
  template <typename Offset, typename T, typename Convert>
  IdVector<T> valuesOfRows(const IdVector<T>& values, const IdVector<Offset>& firstOf, const IdVector<int>& order, Convert convert)
  {
    IdVector<T> result;
    result.reserve(values.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
      if (i + 16 < order.size()) {
        INFOMAP_PREFETCH(firstOf.data() + order[i + 16]);
        INFOMAP_PREFETCH(values.data() + firstOf[order[i + 8]]);
      }
      for (Offset at = firstOf[order[i]]; at < firstOf[order[i] + 1]; ++at)
        result.push_back(convert(values[at]));
    }
    return result;
  }

  template <typename Offset>
  IdVector<Offset> firstOfRows(const IdVector<Offset>& firstOf, const IdVector<int>& order)
  {
    IdVector<Offset> result;
    result.reserve(firstOf.size());
    result.push_back(0);
    for (const int row : order)
      result.push_back(result.back() + firstOf[row + 1] - firstOf[row]);
    return result;
  }

  template <typename T>
  T same(T value) { return value; }

} // namespace

double FlowGraph::totalEnterFlow() const
{
  const auto& flows = isUndirected() ? exit : enter;
  return std::accumulate(flows.begin(), flows.end(), 0.0);
}

void FlowGraph::reorder(const IdVector<int>& order)
{
  if (!firstLink.empty()) {
    IdVector<int> numberOf(n);
    for (int i = 0; i < n; ++i)
      numberOf[order[i]] = i;
    neighbour = valuesOfRows(neighbour, firstLink, order, [&](int unit) { return numberOf[unit]; });
    if (!linkFlow.empty())
      linkFlow = valuesOfRows(linkFlow, firstLink, order, same<float>);
    firstLink = firstOfRows(firstLink, order);
  }
  reorderValues(flow, order);
  reorderValues(exit, order);
  reorderValues(enter, order);
  reorderValues(numUnits, order);
  reorderValues(codewordTerm, order);
  if (firstPartOf.empty()) {
    reorderValues(physicalNode, order);
  } else {
    physicalNode = valuesOfRows(physicalNode, firstPartOf, order, same<int>);
    partFlow = valuesOfRows(partFlow, firstPartOf, order, same<double>);
    firstPartOf = firstOfRows(firstPartOf, order);
  }
}

FlowGraph makeFlowGraph(const ColumnarLevel& leaves, bool isUndirected, const IdVector<int>& physicalNodes)
{
  FlowGraph graph;
  graph.n = leaves.n;
  graph.flow = leaves.flow;
  graph.exit = leaves.exit;
  if (!isUndirected)
    graph.enter = leaves.enter;
  addLinks(graph, leaves);
  if (!physicalNodes.empty()) {
    graph.physicalNode = physicalNodes;
    graph.numPhysicalNodes = *std::max_element(physicalNodes.begin(), physicalNodes.end()) + 1;
  }
  return graph;
}

FlowGraph aggregate(const FlowGraph& graph, UnitKind kind, const UnitModules& modules, const IdVector<int>* parentOf, bool withLinks)
{
  const bool ofModules = kind == UnitKind::modules;
  const auto& moduleOf = modules.moduleOf;
  FlowGraph result;
  result.n = modules.numModules;
  result.flow.assign(result.n, 0.0);
  result.exit.assign(result.n, 0.0);
  result.numUnits.assign(result.n, 0);
  if (!graph.isUndirected())
    result.enter.assign(result.n, 0.0);
  for (int unit = 0; unit < graph.n; ++unit) {
    const int module = moduleOf[unit];
    result.flow[module] += graph.useOf(unit, kind);
    result.exit[module] += graph.exit[unit];
    result.numUnits[module] += ofModules || graph.numUnits.empty() ? 1 : graph.numUnits[unit];
    if (!graph.isUndirected())
      result.enter[module] += graph.enter[unit];
  }

  const bool havePhysicalNodes = !ofModules && graph.havePhysicalNodes();
  if (!withLinks)
    removeFlowInside(result, graph, moduleOf);
  if (withLinks || havePhysicalNodes) {
    const Groups units(moduleOf, result.n);
    if (withLinks)
      addLinksBetweenModules(result, graph, moduleOf, units, parentOf);
    if (havePhysicalNodes)
      addPhysicalNodes(result, graph, units);
  }
  return result;
}

FlowGraph selectUnits(const FlowGraph& graph, const IdVector<int>& units, const IdVector<int>& numberOf, const IdVector<int>& parentOf)
{
  FlowGraph result;
  result.n = static_cast<int>(units.size());
  result.flow = valuesAt(graph.flow, units);
  result.exit = valuesAt(graph.exit, units);
  if (!graph.isUndirected())
    result.enter = valuesAt(graph.enter, units);

  result.firstLink.reserve(result.n + 1);
  result.firstLink.push_back(0);
  for (const int unit : units) {
    graph.forEachLink(unit, [&](int neighbour, double flow) {
      if (parentOf[neighbour] != parentOf[unit])
        return;
      result.neighbour.push_back(numberOf[neighbour]);
      result.linkFlow.push_back(static_cast<float>(flow));
    });
    result.firstLink.push_back(static_cast<unsigned int>(result.neighbour.size()));
  }

  if (graph.havePhysicalNodes()) {
    result.numPhysicalNodes = graph.numPhysicalNodes;
    result.firstPartOf.reserve(result.n + 1);
    result.firstPartOf.push_back(0);
    for (const int unit : units) {
      for (int part = graph.firstPart(unit); part < graph.firstPart(unit + 1); ++part) {
        result.physicalNode.push_back(graph.physicalNode[part]);
        result.partFlow.push_back(graph.flowOfPart(part));
      }
      result.firstPartOf.push_back(static_cast<int>(result.physicalNode.size()));
    }
  }
  return result;
}

} // namespace infomap
