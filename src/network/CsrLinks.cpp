/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "CsrLinks.h"
#include "../utils/format.h"

#include <algorithm>
#include <numeric>
#include <cmath>
#include <stdexcept>

namespace infomap {

namespace {

  // The positions of the links, ordered by source, target and arrival. A counting sort by
  // source keeps the arrival order and leaves only the links of each node to sort. Sorting
  // positions and not links takes a quarter of the memory, and one sort of them all would
  // jump around the whole array on every comparison.
  std::vector<unsigned int> sortedOrder(const std::vector<LinkTriple>& links, unsigned int numNodes)
  {
    std::vector<unsigned int> rowStart(static_cast<std::size_t>(numNodes) + 1, 0);
    for (const auto& link : links)
      ++rowStart[link.source + 1];
    std::partial_sum(rowStart.begin(), rowStart.end(), rowStart.begin());

    std::vector<unsigned int> order(links.size());
    std::vector<unsigned int> next(rowStart.begin(), rowStart.end() - 1);
    for (std::size_t i = 0; i < links.size(); ++i)
      order[next[links[i].source]++] = static_cast<unsigned int>(i);

    for (unsigned int s = 0; s < numNodes; ++s) {
      std::sort(order.begin() + rowStart[s], order.begin() + rowStart[s + 1], [&links](unsigned int a, unsigned int b) {
        return links[a].target != links[b].target ? links[a].target < links[b].target : a < b;
      });
    }
    return order;
  }

} // namespace

void requireLinkWeight(unsigned int source, unsigned int target, double weight)
{
  if (!std::isfinite(weight) || weight < 0) {
    throw std::invalid_argument(
        fmt::format(FMT_STRING("Link weight must be finite and non-negative, got {} for link ({}, {})"), weight, source, target));
  }
}

NodeIndexer::NodeIndexer(const std::vector<unsigned int>& nodeIds)
    : m_nodeIds(nodeIds)
{
  if (nodeIds.empty())
    return;
  const auto numNodes = static_cast<unsigned int>(nodeIds.size());
  const unsigned int maxId = nodeIds.back();
  if (maxId / 4 >= numNodes)
    return;
  m_indexById.resize(static_cast<std::size_t>(maxId) + 1);
  for (unsigned int i = 0; i < numNodes; ++i)
    m_indexById[nodeIds[i]] = i;
}

unsigned int NodeIndexer::search(unsigned int id) const
{
  return static_cast<unsigned int>(std::lower_bound(m_nodeIds.begin(), m_nodeIds.end(), id) - m_nodeIds.begin());
}

void CsrLinks::start(unsigned int numNodes, std::size_t maxNumLinks)
{
  clear();
  m_offsets.assign(static_cast<std::size_t>(numNodes) + 1, 0);
  m_targets.reserve(maxNumLinks);
  m_weights.reserve(maxNumLinks);
}

void CsrLinks::finish()
{
  endRows();
  m_flows.assign(m_targets.size(), 0.0);
}

unsigned int CsrLinks::buildFrom(std::vector<LinkTriple>& links, unsigned int numNodes)
{
  const auto order = sortedOrder(links, numNodes);
  start(numNodes, links.size());
  unsigned int numSelfLinks = 0;
  for (std::size_t i = 0; i < order.size();) {
    const auto& link = links[order[i]];
    double weight = link.weight;
    for (++i; i < order.size() && links[order[i]].source == link.source && links[order[i]].target == link.target; ++i)
      weight += links[order[i]].weight;
    if (link.source == link.target)
      ++numSelfLinks;
    add(link.source, link.target, weight);
  }
  endRows();
  std::vector<LinkTriple>().swap(links);
  return numSelfLinks;
}

void CsrLinks::clear()
{
  m_offsets.clear();
  m_targets.clear();
  m_weights.clear();
  m_flows.clear();
  m_currentRow = 0;
  std::deque<SummedLink>().swap(m_summedLinks);
}

void CsrLinks::release()
{
  *this = CsrLinks();
}

std::size_t CsrLinks::find(unsigned int source, unsigned int target) const
{
  const auto first = m_targets.begin() + rowBegin(source);
  const auto last = m_targets.begin() + rowEnd(source);
  return static_cast<std::size_t>(std::lower_bound(first, last, target) - m_targets.begin());
}

void CsrLinks::sumOppositeLinks()
{
  if (!m_summedLinks.empty() || m_offsets.empty())
    return;

  // In place, in one pass over the rows in order. A link s t with t < s is dropped when its
  // opposite link t s exists, and its weight is added to t s. Row t is compacted already, as
  // t < s, and still holds t s, which is not dropped since s > t. Compacting keeps the order
  // of each row.
  const auto numNodes = static_cast<unsigned int>(m_offsets.size()) - 1;
  unsigned int numKept = 0;
  unsigned int begin = 0;
  for (unsigned int s = 0; s < numNodes; ++s) {
    const unsigned int end = m_offsets[s + 1];
    m_offsets[s] = numKept;
    for (unsigned int e = begin; e < end; ++e) {
      const auto t = m_targets[e];
      const auto weight = m_weights[e];
      if (t < s) {
        const std::size_t opposite = find(t, s);
        if (opposite < m_offsets[t + 1] && m_targets[opposite] == s) {
          auto& oppositeWeight = m_weights[opposite];
          m_summedLinks.push_back({ s, t, weight, oppositeWeight });
          oppositeWeight += weight;
          continue;
        }
      }
      m_targets[numKept] = t;
      m_weights[numKept] = weight;
      ++numKept;
    }
    begin = end;
  }
  m_offsets[numNodes] = numKept;
  if (m_summedLinks.empty())
    return; // every link stayed in place

  // Shrinking keeps the allocation, so the view needs no memory of its own
  m_targets.resize(numKept);
  m_weights.resize(numKept);
  std::vector<double>().swap(m_flows); // free it before sizing it for the view
  m_flows.assign(numKept, 0.0);
}

void CsrLinks::restoreOppositeLinks()
{
  if (m_summedLinks.empty())
    return;

  // Give each summed link its weight as entered back. Subtracting the dropped weight would
  // not, as floating-point addition rounds.
  for (const auto& summed : m_summedLinks)
    m_weights[find(summed.target, summed.source)] = summed.oppositeWeight;
  std::vector<double>().swap(m_flows); // the view's flows belong to its links

  // Rebuild the rows with the dropped links merged back in target order
  const auto numNodes = static_cast<unsigned int>(m_offsets.size()) - 1;
  CsrLinks entered;
  entered.start(numNodes, m_targets.size() + m_summedLinks.size());
  auto summed = m_summedLinks.cbegin();
  const auto summedEnd = m_summedLinks.cend();
  for (unsigned int s = 0; s < numNodes; ++s) {
    for (unsigned int e = rowBegin(s); e < rowEnd(s); ++e) {
      for (; summed != summedEnd && summed->source == s && summed->target < m_targets[e]; ++summed)
        entered.add(s, summed->target, summed->weight);
      entered.add(s, m_targets[e], m_weights[e]);
    }
    for (; summed != summedEnd && summed->source == s; ++summed)
      entered.add(s, summed->target, summed->weight);
  }
  *this = std::move(entered); // frees the view before the flows are sized
  finish();
}

} // namespace infomap
