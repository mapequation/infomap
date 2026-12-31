/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "StateLinks.h"
#include "../utils/format.h"

#include <algorithm>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace infomap {

// --- Edit ---

void StateLinks::countIgnored(double weight)
{
  ++m_totals.numLinksIgnored;
  m_totals.linkWeightIgnored += weight;
}

void StateLinks::countSkippedSelfLink(double weight)
{
  ++m_totals.numSelfLinksFound;
  m_totals.linkWeightAdded += weight;
}

bool StateLinks::add(unsigned int sourceId, unsigned int targetId, double weight)
{
  if (m_isBuilt)
    reopen();

  m_totals.linkWeightAdded += weight;
  m_totals.sumLinkWeight += weight;
  if (sourceId == targetId) {
    ++m_totals.numSelfLinksFound;
    ++m_totals.numSelfLinks;
    m_totals.sumSelfLinkWeight += weight;
  }

  if (m_isEditable)
    return addToMap(sourceId, targetId, weight);
  m_entered.push_back({ sourceId, targetId, weight });
  return true;
}

bool StateLinks::addToMap(unsigned int sourceId, unsigned int targetId, double weight)
{
  m_outWeights[sourceId] += weight;
  const auto inserted = m_editable[sourceId].insert({ targetId, { weight, 0.0 } });
  if (inserted.second) {
    ++m_totals.numLinks;
    return true;
  }
  inserted.first->second.weight += weight;
  ++m_totals.numAggregatedLinks;
  if (sourceId == targetId)
    --m_totals.numSelfLinks;
  return false;
}

bool StateLinks::remove(unsigned int sourceId, unsigned int targetId)
{
  makeEditable();
  const auto source = m_editable.find(sourceId);
  if (source == m_editable.end())
    return false;
  auto& outLinks = source->second;
  const auto link = outLinks.find(targetId);
  if (link == outLinks.end())
    return false;

  if (m_isBuilt)
    reopen(); // with this link counted
  const double weight = link->second.weight;
  outLinks.erase(link);
  if (outLinks.empty()) {
    m_editable.erase(source);
  } else if (m_totals.numAggregatedLinks > 0) {
    // How many links were merged into this one is not known, so the count is not exact
    --m_totals.numAggregatedLinks;
  }

  --m_totals.numLinks;
  m_totals.sumLinkWeight -= weight;
  m_totals.linkWeightAdded -= weight;
  if (sourceId == targetId) {
    --m_totals.numSelfLinksFound;
    --m_totals.numSelfLinks;
    m_totals.sumSelfLinkWeight -= weight;
  }
  m_outWeights[sourceId] -= weight;
  return true;
}

void StateLinks::setFactored(std::unique_ptr<ImplicitLinks::Build> build, unsigned long long numLinks, unsigned int numSelfLinks, std::vector<unsigned int> nodeIds)
{
  m_factored = std::make_shared<ImplicitLinks>();
  m_factored->build = std::move(build);
  m_factored->numLinks = numLinks;
  m_nodeIds = std::move(nodeIds);
  buildFactored();
  m_isBuilt = true;

  // The counts that adding the links one by one gives
  m_totals.numLinks = static_cast<unsigned int>(std::min<unsigned long long>(numLinks, std::numeric_limits<unsigned int>::max()));
  m_totals.numAggregatedLinks = 0;
  m_totals.numSelfLinksFound += numSelfLinks;
  m_totals.numSelfLinks = numSelfLinks;
}

void StateLinks::release()
{
  Totals totals = m_totals;
  // Links that were never built were never merged or counted, so neither are their self-links
  if (!m_isEditable && !m_isBuilt)
    totals.numSelfLinks = 0;
  const bool isEditable = m_isEditable;
  clear();
  m_totals = totals;
  m_isEditable = isEditable;
  m_isBuilt = true;
}

// --- Change form ---

void StateLinks::build(std::vector<unsigned int> nodeIds)
{
  if (m_isBuilt)
    return;
  m_nodeIds = std::move(nodeIds);
  if (m_isEditable) {
    buildFromMap();
  } else {
    buildFromList();
  }
  m_isBuilt = true;
}

void StateLinks::buildFromList()
{
  // The list is released by the build, so the ids are replaced in place
  const std::size_t numEntered = m_entered.size();
  {
    const NodeIndexer indexOf(m_nodeIds);
    for (auto& link : m_entered) {
      link.source = indexOf(link.source);
      link.target = indexOf(link.target);
    }
  }
  m_totals.numSelfLinks = m_rows.buildFrom(m_entered, static_cast<unsigned int>(m_nodeIds.size()));
  m_rows.finish();
  m_totals.numLinks = m_rows.numLinks();
  m_totals.numAggregatedLinks = static_cast<unsigned int>(numEntered) - m_totals.numLinks;
  m_outWeights.clear();
}

void StateLinks::buildFromMap()
{
  const NodeIndexer indexOf(m_nodeIds);
  m_rows.start(static_cast<unsigned int>(m_nodeIds.size()), m_totals.numLinks);
  for (const auto& source : m_editable) {
    const unsigned int s = indexOf(source.first);
    for (const auto& link : source.second)
      m_rows.add(s, indexOf(link.first), link.second.weight);
  }
  m_rows.finish();

  std::size_t e = 0;
  for (const auto& source : m_editable) {
    for (const auto& link : source.second)
      m_rows.flow(e++) = link.second.flow;
  }
}

void StateLinks::buildFactored()
{
  m_factored->finalize(m_nodeIds);

  // Summed per source node first
  double sumLinkWeight = 0.0;
  double sumSelfLinkWeight = 0.0;
  for (unsigned int s = 0; s < m_factored->numNodes(); ++s) {
    sumLinkWeight += m_factored->outWeight(s);
    sumSelfLinkWeight += m_factored->selfLinkWeight(s);
  }
  m_totals.sumLinkWeight += sumLinkWeight;
  m_totals.linkWeightAdded += sumLinkWeight;
  m_totals.sumSelfLinkWeight += sumSelfLinkWeight;

  // No link has a row of its own
  m_rows.release();
  m_rows.start(m_factored->numNodes(), 0);
  m_rows.finish();
  m_outWeights.clear();
}

void StateLinks::addNodesWithoutLinks(const std::vector<unsigned int>& nodeIds)
{
  m_nodeIds.insert(m_nodeIds.end(), nodeIds.begin(), nodeIds.end());
  m_rows.addEmptyRows(nodeIds.size());
}

void StateLinks::reopen()
{
  if (!m_isBuilt)
    return;
  if (m_factored) {
    listFactoredLinks();
    return;
  }
  setUndirectedView(false);
  m_isBuilt = false;
  if (m_isEditable)
    return; // the map still has them

  // Every change after a build costs a new build of all links. Input is added in full first.
  m_entered.reserve(m_rows.numLinks());
  forEach([this](unsigned int s, unsigned int t, double weight, double) {
    m_entered.push_back({ m_nodeIds[s], m_nodeIds[t], weight });
  });
  m_rows.clear();
}

void StateLinks::listFactoredLinks()
{
  if (!m_factored)
    return;
  if (m_factored->numLinks > std::numeric_limits<unsigned int>::max()) {
    throw std::runtime_error(fmt::format(FMT_STRING("The multilayer network stands for {} links between state nodes, more than can be stored as links of their own."), m_factored->numLinks));
  }
  std::vector<LinkTriple> links;
  links.reserve(m_totals.numLinks);
  forEach([&](unsigned int s, unsigned int t, double weight, double) {
    links.push_back({ m_nodeIds[s], m_nodeIds[t], weight });
  });
  m_factored.reset();
  m_entered.swap(links);
  m_rows.clear();
  m_outWeights.clear();
  m_isBuilt = false;
}

void StateLinks::makeEditable()
{
  if (m_isEditable)
    return;
  setUndirectedView(false);
  m_outWeights.clear();
  // Ids come in ascending order, so with the end as a hint each one takes constant time
  for (unsigned int s = 0; s < m_nodeIds.size(); ++s) {
    if (m_rows.outDegree(s) == 0)
      continue;
    auto& outLinks = m_editable.emplace_hint(m_editable.end(), m_nodeIds[s], OutLinks())->second;
    double outWeight = 0.0;
    for (const auto e : m_rows.row(s)) {
      outLinks.insert(outLinks.end(), { m_nodeIds[m_rows.target(e)], { m_rows.weight(e), m_rows.flow(e) } });
      outWeight += m_rows.weight(e);
    }
    m_outWeights.emplace_hint(m_outWeights.end(), m_nodeIds[s], outWeight);
  }
  m_isEditable = true;
  m_isBuilt = false;
}

void StateLinks::setUndirectedView(bool undirected)
{
  const unsigned int numSummedBefore = m_rows.numSummedLinks();
  if (undirected) {
    m_rows.sumOppositeLinks();
  } else {
    m_rows.restoreOppositeLinks();
  }
  const unsigned int numSummed = m_rows.numSummedLinks();
  if (numSummed == numSummedBefore)
    return;
  m_totals.numLinks = m_rows.numLinks();
  m_totals.numAggregatedLinks += numSummed - numSummedBefore;
  if (!m_isEditable)
    m_outWeights.clear();
}

// --- Read ---

double StateLinks::sumFlow() const
{
  if (!m_factored)
    return std::accumulate(m_rows.flows().begin(), m_rows.flows().end(), 0.0);
  double sum = 0.0;
  for (unsigned int s = 0; s < m_factored->numNodes(); ++s)
    sum += m_factored->outFlow(s);
  return sum;
}

std::map<unsigned int, double>& StateLinks::outWeights()
{
  if (!m_isEditable && m_outWeights.empty()) {
    std::vector<double> outWeights(m_nodeIds.size(), 0.0);
    forEach([&](unsigned int s, unsigned int, double weight, double) { outWeights[s] += weight; });
    for (unsigned int s = 0; s < m_nodeIds.size(); ++s) {
      if (outWeights[s] != 0.0)
        m_outWeights.emplace_hint(m_outWeights.end(), m_nodeIds[s], outWeights[s]);
    }
  }
  return m_outWeights;
}

} // namespace infomap
