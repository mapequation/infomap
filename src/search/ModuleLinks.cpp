/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ModuleLinks.h"
#include "PartitionSearch.h"

#include <algorithm>
#include <limits>
#include <numeric>

namespace infomap {

namespace {
  constexpr unsigned int none = std::numeric_limits<unsigned int>::max();

  // Adds up the flow to each target module of one source module at a time. A std::map does
  // it in fewer lines, but then a whole run takes 10 to 25 % more instructions.
  class FlowByTarget {
  public:
    using Link = std::pair<unsigned int, double>;

    explicit FlowByTarget(unsigned int numModules) : m_slot(numModules, none) {}

    void add(unsigned int target, double flow)
    {
      if (m_slot[target] == none) {
        m_slot[target] = static_cast<unsigned int>(m_links.size());
        m_links.emplace_back(target, flow);
      } else {
        m_links[m_slot[target]].second += flow;
      }
    }

    // Call `use` with each summed link in the order of the targets, and start over
    template <typename Use>
    void take(Use use)
    {
      std::sort(m_links.begin(), m_links.end(), [](const Link& a, const Link& b) { return a.first < b.first; });
      for (const Link& link : m_links) {
        m_slot[link.first] = none;
        use(link);
      }
      m_links.clear();
    }

  private:
    std::vector<unsigned int> m_slot; // The place in m_links of each target
    std::vector<Link> m_links;
  };

  // Turn the number of items of each bucket, in the element after its own, into where it starts
  void countsToStarts(std::vector<unsigned int>& start)
  {
    std::partial_sum(start.begin(), start.end(), start.begin());
  }
} // namespace

void ModuleLinks::read(const std::vector<InfoNode*>& nodes, const DenseNodes& dense, bool undirected)
{
  const auto forEachLink = [&](auto use) {
    for (InfoNode* node : nodes) {
      for (const auto& e : node->outEdges()) {
        unsigned int source = node->index;
        unsigned int target = dense.moduleOf(*e.neighbour);
        if (source == target)
          continue;
        if (undirected && source > target)
          std::swap(source, target);
        use(source, target, e.flow);
      }
    }
  };

  // Sort the links by source module, by counting them first
  m_start.assign(m_numModules + 1, 0);
  forEachLink([&](unsigned int source, unsigned int, double) { ++m_start[source + 1]; });
  countsToStarts(m_start);
  m_links.resize(m_start.back());
  std::vector<unsigned int> next(m_start.begin(), m_start.end() - 1);
  forEachLink([&](unsigned int source, unsigned int target, double flow) { m_links[next[source]++] = { target, flow }; });
}

void ModuleLinks::sum()
{
  FlowByTarget flowByTarget(m_numModules);
  m_inDegree.assign(m_numModules, 0);
  unsigned int numLinks = 0;
  for (unsigned int source = 0; source < m_numModules; ++source) {
    for (unsigned int k = m_start[source]; k < m_start[source + 1]; ++k)
      flowByTarget.add(m_links[k].first, m_links[k].second);
    // The summed links are at most as many as the links read so far, so they can take over the
    // front of the list
    m_start[source] = numLinks;
    flowByTarget.take([&](const Link& link) {
      ++m_inDegree[link.first];
      m_links[numLinks++] = link;
    });
  }
  m_start[m_numModules] = numLinks;
}

void ModuleLinks::sumLinksOnDemand(const std::vector<InfoNode*>& nodes, const PartitionSearch& search)
{
  // Sort the nodes by module, by counting them first
  std::vector<unsigned int> nodeStart(m_numModules + 1, 0);
  for (const InfoNode* node : nodes)
    ++nodeStart[node->index + 1];
  countsToStarts(nodeStart);
  std::vector<InfoNode*> nodesByModule(nodes.size());
  {
    std::vector<unsigned int> next(nodeStart.begin(), nodeStart.end() - 1);
    for (InfoNode* node : nodes)
      nodesByModule[next[node->index]++] = node;
  }

  FlowByTarget flowByTarget(m_numModules);
  PartitionSearch::EdgeScratch edgeScratch;
  m_start.assign(m_numModules + 1, 0);
  m_inDegree.assign(m_numModules, 0);
  m_isQueued = true;
  unsigned int numLinks = 0;
  for (unsigned int source = 0; source < m_numModules; ++source) {
    for (unsigned int k = nodeStart[source]; k < nodeStart[source + 1]; ++k) {
      for (const auto& e : search.outEdges(*nodesByModule[k], edgeScratch)) {
        if (e.neighbour->index != source)
          flowByTarget.add(e.neighbour->index, e.flow);
      }
    }
    m_start[source] = numLinks;
    flowByTarget.take([&](const Link& link) {
      ++m_inDegree[link.first];
      m_queue.push(link);
      ++numLinks;
    });
  }
  m_start[m_numModules] = numLinks;
}

void ModuleLinks::addTo(const std::vector<InfoNode*>& modules)
{
  // The degrees are known, so the edges are written without reading the modules at the other end
  std::vector<InfoEdge*> nextInEdge(m_numModules, nullptr);
  for (unsigned int m = 0; m < m_numModules; ++m) {
    if (modules[m] == nullptr)
      continue;
    modules[m]->makeEdges(m_start[m + 1] - m_start[m], m_inDegree[m]);
    nextInEdge[m] = modules[m]->inEdges().begin();
  }
  for (unsigned int m = 0; m < m_numModules; ++m) {
    if (m_start[m] == m_start[m + 1])
      continue;
    InfoEdge* outEdge = modules[m]->outEdges().begin();
    for (unsigned int k = m_start[m]; k < m_start[m + 1]; ++k) {
      const Link link = m_isQueued ? m_queue.pop() : m_links[k];
      *outEdge++ = { modules[link.first], link.second };
      *nextInEdge[link.first]++ = { modules[m], link.second };
    }
  }
}

} // namespace infomap
