/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ModuleLinks.h"
#include "../PartitionTree.h"
#include "../../utils/Range.h"
#include "../../utils/VectorMap.h"

#include <algorithm>
#include <numeric>
#include <utility>

namespace infomap {

namespace {
  // Turn the number of items of each bucket, in the element after its own, into where it starts
  void countsToStarts(std::vector<unsigned int>& start)
  {
    std::partial_sum(start.begin(), start.end(), start.begin());
  }
} // namespace

void ModuleLinks::read(const std::vector<InfoNode*>& nodes, const PartitionTree& tree, const DenseNodes& dense, bool undirected)
{
  PartitionTree::EdgeScratch edgeScratch;
  const auto forEachLink = [&](auto use) {
    for (InfoNode* node : nodes) {
      for (const auto& e : tree.outEdges(*node, edgeScratch)) {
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
  VectorMap<Link> links(m_numModules);
  m_inDegree.assign(m_numModules, 0);
  unsigned int numLinks = 0;
  for (unsigned int source = 0; source < m_numModules; ++source) {
    links.startRound();
    for (const Link& link : rowOf(m_links, m_start, source))
      links.add(link.target, link);
    // The summed links are at most as many as the links read so far, so they can take over the
    // front of the list
    m_start[source] = numLinks;
    std::sort(links.begin(), links.end());
    for (const Link& link : links) {
      ++m_inDegree[link.target];
      m_links[numLinks++] = link;
    }
  }
  m_start[m_numModules] = numLinks;
}

void ModuleLinks::sumLinksOnDemand(const std::vector<InfoNode*>& nodes, const PartitionTree& tree, std::size_t maxLinks)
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

  VectorMap<Link> links(m_numModules);
  PartitionTree::EdgeScratch edgeScratch;
  m_start.assign(m_numModules + 1, 0);
  m_inDegree.assign(m_numModules, 0);
  m_isQueued = true;
  for (unsigned int source = 0; source < m_numModules; ++source) {
    links.startRound();
    for (InfoNode* node : rowOf(nodesByModule, nodeStart, source)) {
      for (const auto& e : tree.outEdges(*node, edgeScratch)) {
        if (e.neighbour->index != source)
          links.add(e.neighbour->index, { e.neighbour->index, e.flow });
      }
    }
    std::sort(links.begin(), links.end());
    for (const Link& link : links) {
      ++m_inDegree[link.target];
      if (!m_areOnlyCounted)
        m_queue.push(link);
    }
    m_start[source + 1] = m_start[source] + links.size();
    if (!m_areOnlyCounted && m_start[source + 1] > maxLinks) {
      m_areOnlyCounted = true;
      m_queue = {};
    }
  }
}

VirtualModuleEdges::Degrees ModuleLinks::degrees() const
{
  VirtualModuleEdges::Degrees degrees;
  degrees.out.resize(m_numModules);
  for (unsigned int m = 0; m < m_numModules; ++m)
    degrees.out[m] = m_start[m + 1] - m_start[m];
  degrees.in = m_inDegree;
  return degrees;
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
    for (const auto k : rowPositions(m_start, m)) {
      const Link link = m_isQueued ? m_queue.pop() : m_links[k];
      *outEdge++ = { modules[link.target], link.flow };
      *nextInEdge[link.target]++ = { modules[m], link.flow };
    }
  }
}

} // namespace infomap
