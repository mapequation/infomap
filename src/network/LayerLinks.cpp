/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "LayerLinks.h"
#include "../utils/Range.h"

#include <algorithm>
#include <cstddef>
#include <numeric>

namespace infomap {

constexpr unsigned int LayerLinks::noNode;

namespace {

  // The ids at either end of the links, ascending and once each
  std::vector<unsigned int> nodeIdsOf(const std::vector<LinkTriple>& links)
  {
    unsigned int maxId = 0;
    for (const auto& link : links)
      maxId = std::max({ maxId, link.source, link.target });

    std::vector<unsigned int> ids;
    // Marking them takes linear time, but memory for every id up to the largest
    const bool dense = maxId / 64 <= links.size();
    if (dense) {
      std::vector<bool> isUsed(static_cast<std::size_t>(maxId) + 1, false);
      for (const auto& link : links) {
        isUsed[link.source] = true;
        isUsed[link.target] = true;
      }
      for (std::size_t id = 0; id < isUsed.size(); ++id) {
        if (isUsed[id])
          ids.push_back(static_cast<unsigned int>(id));
      }
      return ids;
    }
    ids.reserve(2 * links.size());
    for (const auto& link : links) {
      ids.push_back(link.source);
      ids.push_back(link.target);
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    ids.shrink_to_fit();
    return ids;
  }

} // namespace

bool LayerLinks::add(unsigned int sourceId, unsigned int targetId, double weight)
{
  requireLinkWeight(sourceId, targetId, weight);
  if (weight == 0)
    return false;

  if (!m_rows.empty())
    reopen();
  m_added.push_back({ sourceId, targetId, weight });
  return true;
}

void LayerLinks::add(LayerLinks other)
{
  reopen();
  other.reopen();
  m_added.insert(m_added.end(), other.m_added.begin(), other.m_added.end());
}

void LayerLinks::reopen()
{
  if (m_rows.empty())
    return;
  for (unsigned int s = 0; s < numNodes(); ++s) {
    for (const auto e : m_rows.row(s))
      m_added.push_back({ m_nodeIds[s], m_nodeIds[m_rows.target(e)], m_rows.weight(e) });
  }
  m_rows.clear();
}

void LayerLinks::build()
{
  if (m_added.empty())
    return;

  m_nodeIds = nodeIdsOf(m_added);
  m_outWeights.assign(numNodes(), 0.0);
  const NodeIndexer indexOf(m_nodeIds);
  for (auto& link : m_added) {
    link.source = indexOf(link.source);
    link.target = indexOf(link.target);
    m_outWeights[link.source] += link.weight;
  }
  m_rows.buildFrom(m_added, numNodes());
}

LayerLinks LayerLinks::withOppositeLinks() const
{
  LayerLinks result;
  result.m_nodeIds = m_nodeIds;
  result.m_outWeights = m_outWeights;

  // The links by target, which are the opposite links by source
  std::vector<unsigned int> inOffsets(static_cast<std::size_t>(numNodes()) + 1, 0);
  for (const unsigned int target : m_rows.targets())
    ++inOffsets[target + 1];
  std::partial_sum(inOffsets.begin(), inOffsets.end(), inOffsets.begin());

  struct InLink {
    unsigned int source;
    double weight;
  };
  std::vector<InLink> inLinks(m_rows.numLinks());
  std::vector<unsigned int> next(inOffsets.begin(), inOffsets.end() - 1);
  for (unsigned int s = 0; s < numNodes(); ++s) {
    for (const auto e : m_rows.row(s)) {
      const unsigned int t = m_rows.target(e);
      inLinks[next[t]++] = { s, m_rows.weight(e) };
      if (t != s)
        result.m_outWeights[t] += m_rows.weight(e);
    }
  }

  // Merge the two sorted rows of each node
  result.m_rows.start(numNodes(), 2 * static_cast<std::size_t>(m_rows.numLinks()));
  for (unsigned int s = 0; s < numNodes(); ++s) {
    const auto outLinks = m_rows.row(s);
    const auto oppositeLinks = rowOf(inLinks, inOffsets, s);
    auto out = outLinks.begin();
    auto in = oppositeLinks.begin();
    const auto outEnd = outLinks.end();
    const auto inEnd = oppositeLinks.end();
    while (out != outEnd || in != inEnd) {
      const bool takeOut = out != outEnd && (in == inEnd || m_rows.target(*out) <= in->source);
      const bool takeIn = in != inEnd && (out == outEnd || in->source <= m_rows.target(*out));
      const unsigned int target = takeOut ? m_rows.target(*out) : in->source;
      double weight = takeOut ? m_rows.weight(*out) : in->weight;
      if (takeOut && takeIn && target != s)
        weight += in->weight;
      result.m_rows.add(s, target, weight);
      if (takeOut)
        ++out;
      if (takeIn)
        ++in;
    }
  }
  result.m_rows.endRows();
  return result;
}

unsigned int LayerLinks::find(unsigned int physicalId) const
{
  const auto it = std::lower_bound(m_nodeIds.begin(), m_nodeIds.end(), physicalId);
  return it != m_nodeIds.end() && *it == physicalId ? static_cast<unsigned int>(it - m_nodeIds.begin()) : noNode;
}

bool LayerLinks::hasLink(unsigned int source, unsigned int target) const
{
  const auto targets = m_rows.targetsOf(source);
  return std::binary_search(targets.begin(), targets.end(), target);
}

} // namespace infomap
