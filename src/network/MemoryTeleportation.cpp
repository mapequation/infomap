/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "MemoryTeleportation.h"

#include <algorithm>
#include <numeric>
#include <utility>

namespace infomap {

MemoryTeleportation::MemoryTeleportation(unsigned int numPhysicalNodes, std::vector<State> states, std::vector<unsigned int> memoryStart, std::vector<Memory> memories)
    : m_states(std::move(states)), m_memoryStart(std::move(memoryStart)), m_memories(std::move(memories)), m_physicalNodes(numPhysicalNodes)
{
  pairPhysicalNodes();
  sumOverAllStates();
}

void MemoryTeleportation::pairPhysicalNodes()
{
  // Those that are remembered, and where
  std::vector<std::pair<unsigned int, unsigned int>> pairs;
  pairs.reserve(m_memories.size());
  for (unsigned int i = 0; i < m_states.size(); ++i) {
    for (const Memory& memory : memoriesOf(i))
      pairs.emplace_back(memory.physicalNode, m_states[i].physicalNode);
  }
  std::sort(pairs.begin(), pairs.end());
  pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());

  m_rememberingStart.assign(numPhysicalNodes() + 1, 0);
  m_rememberedStart.assign(numPhysicalNodes() + 1, 0);
  for (const auto& pair : pairs) {
    ++m_rememberingStart[pair.first + 1];
    ++m_rememberedStart[pair.second + 1];
  }
  std::partial_sum(m_rememberingStart.begin(), m_rememberingStart.end(), m_rememberingStart.begin());
  std::partial_sum(m_rememberedStart.begin(), m_rememberedStart.end(), m_rememberedStart.begin());

  m_remembering.reserve(pairs.size());
  m_remembered.resize(pairs.size());
  std::vector<unsigned int> next(m_rememberedStart.begin(), m_rememberedStart.end() - 1);
  for (const auto& pair : pairs) {
    m_remembering.push_back(pair.second);
    m_remembered[next[pair.second]++] = pair.first;
  }
}

void MemoryTeleportation::sumOverAllStates()
{
  std::vector<double> weightOf(numPhysicalNodes(), 0.0);
  double sumFlow = 0.0;
  double sumWeight = 0.0;
  for (const State& state : m_states) {
    m_physicalNodes[state.physicalNode].flow += state.flow;
    weightOf[state.physicalNode] += state.weight;
    sumFlow += state.flow;
    sumWeight += state.weight;
  }
  for (unsigned int node = 0; node < numPhysicalNodes(); ++node) {
    Totals& totals = m_physicalNodes[node];
    totals.landing = sumWeight;
    totals.arriving = sumFlow;
    for (const unsigned int target : remembering(node))
      totals.landing -= weightOf[target];
    for (const unsigned int source : rememberedBy(node))
      totals.arriving -= m_physicalNodes[source].flow;
  }
  for (const Memory& memory : m_memories)
    m_physicalNodes[memory.physicalNode].landing += memory.weight;
}

void MemoryTeleportation::addParts(unsigned int state, Parts& parts) const
{
  Part own;
  own.physicalNode = m_states[state].physicalNode;
  own.count = 1;
  own.flow = m_states[state].flow;
  own.weight = m_states[state].weight;
  parts.push_back(own);
  for (const Memory& memory : memoriesOf(state)) {
    Part remembered;
    remembered.physicalNode = memory.physicalNode;
    remembered.count = 1;
    remembered.memory = memory.weight;
    parts.push_back(remembered);
  }
}

void MemoryTeleportation::sumParts(Parts& parts)
{
  std::sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.physicalNode < b.physicalNode; });
  std::size_t numParts = 0;
  for (const Part& part : parts) {
    if (numParts > 0 && parts[numParts - 1].physicalNode == part.physicalNode)
      parts[numParts - 1] += part;
    else
      parts[numParts++] = part;
  }
  parts.resize(numParts);
}

void MemoryTeleportation::addEnterExitFlow(const Parts& parts, double& enter, double& exit) const
{
  double fromAll = 0.0;
  double toAll = 0.0;
  for (const Part& part : parts) {
    const Totals& totals = m_physicalNodes[part.physicalNode];
    fromAll += totals.arriving * part.weight + totals.flow * part.memory;
    toAll += part.flow * totals.landing;
  }
  const auto within = MemoryTeleportVisit(*this, { parts.data(), parts.data() + parts.size() }).flowWithin();
  enter += std::max(0.0, fromAll - within.enter);
  exit += std::max(0.0, toAll - within.exit);
}

MemoryTeleportVisit::MemoryTeleportVisit(const MemoryTeleportation& teleportation, PartRange parts)
    : m_parts(parts), m_rates(scratchRates()), m_nodes(scratchNodes())
{
  if (m_rates.size() < teleportation.numPhysicalNodes())
    m_rates.resize(teleportation.numPhysicalNodes());
  for (const Part& part : parts) {
    Rates& rates = ratesOf(part.physicalNode);
    rates.enter += part.memory;
    rates.flow += part.flow;
    m_flow += part.flow;
    m_weight += part.weight;
    // The weights do not count between two nodes where one is remembered
    if (part.flow != 0.0) {
      for (const unsigned int target : teleportation.remembering(part.physicalNode))
        ratesOf(target).exit -= part.flow;
    }
    if (part.weight != 0.0) {
      for (const unsigned int source : teleportation.rememberedBy(part.physicalNode))
        ratesOf(source).enter -= part.weight;
    }
  }
}

MemoryTeleportVisit::~MemoryTeleportVisit()
{
  for (const unsigned int node : m_nodes)
    m_rates[node] = Rates();
  m_nodes.clear();
}

MemoryTeleportVisit::Rates& MemoryTeleportVisit::ratesOf(unsigned int physicalNode)
{
  Rates& rates = m_rates[physicalNode];
  if (!rates.isSet) {
    rates.isSet = true;
    m_nodes.push_back(physicalNode);
  }
  return rates;
}

// Kept from one visit to the next, since most sets have rates for few of the physical nodes

std::vector<MemoryTeleportVisit::Rates>& MemoryTeleportVisit::scratchRates()
{
  static thread_local std::vector<Rates> rates;
  return rates;
}

std::vector<unsigned int>& MemoryTeleportVisit::scratchNodes()
{
  static thread_local std::vector<unsigned int> nodes;
  return nodes;
}

} // namespace infomap
