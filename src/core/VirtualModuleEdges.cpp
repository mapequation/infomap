/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "VirtualModuleEdges.h"
#include "../utils/Range.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <stdexcept>

namespace infomap {

void VirtualModuleEdges::addLevel(const std::vector<InfoNode*>& nodes, const std::vector<InfoNode*>& modules, const Degrees& degrees)
{
  const auto numNodes = static_cast<unsigned int>(nodes.size());
  const bool nodesAreLeafs = m_levels.empty();
  if (!nodesAreLeafs && numNodes != m_modules.size())
    throw std::logic_error("The nodes do not match the modules of the level below");

  // The ids leave out the modules without nodes, and keep the order of the others
  std::vector<unsigned int> newId(modules.size(), 0);
  std::vector<InfoNode*> modulesById;
  Degrees degreesById;
  for (unsigned int m = 0; m < modules.size(); ++m) {
    if (modules[m] == nullptr)
      continue;
    newId[m] = static_cast<unsigned int>(modulesById.size());
    modulesById.push_back(modules[m]);
    degreesById.out.push_back(degrees.out[m]);
    degreesById.in.push_back(degrees.in[m]);
  }

  Level level;
  level.moduleOf.resize(numNodes);
  if (!nodesAreLeafs)
    level.place.resize(numNodes);
  level.start.assign(modulesById.size() + 1, 0);
  for (unsigned int i = 0; i < numNodes; ++i) {
    const unsigned int node = nodesAreLeafs ? i : idOf(*nodes[i]);
    level.moduleOf[node] = newId[nodes[i]->index];
    if (!nodesAreLeafs)
      level.place[node] = i;
    ++level.start[level.moduleOf[node] + 1];
  }
  std::partial_sum(level.start.begin(), level.start.end(), level.start.begin());
  level.nodes.resize(numNodes);
  std::vector<unsigned int> next(level.start.begin(), level.start.end() - 1);
  for (unsigned int i = 0; i < numNodes; ++i) {
    const unsigned int node = nodesAreLeafs ? i : idOf(*nodes[i]);
    level.nodes[next[level.moduleOf[node]]++] = node;
  }

  level.sums.resize(modulesById.size());

  m_levels.push_back(std::move(level));
  m_modules = std::move(modulesById);
  m_degrees = std::move(degreesById);
}

void VirtualModuleEdges::giveIds() const noexcept
{
  for (unsigned int id = 0; id < m_modules.size(); ++id)
    m_modules[id]->stateId = id;
}

void VirtualModuleEdges::Sums::resize(std::size_t numModules)
{
  m_sums.resize(numModules);
  m_haveSum.resize(numModules / 64 + 1, 0);
  m_haveWord.resize(numModules / 4096 + 1, 0);
}

void VirtualModuleEdges::Sums::moveTo(std::vector<Link>& links)
{
  links.clear();
  for (std::size_t i = 0; i < m_haveWord.size(); ++i) {
    for (auto words = m_haveWord[i]; words != 0; words &= words - 1) {
      const auto word = 64 * i + infomath::lowestBit(words);
      for (auto modules = m_haveSum[word]; modules != 0; modules &= modules - 1) {
        const auto module = static_cast<unsigned int>(64 * word + infomath::lowestBit(modules));
        links.push_back({ module, m_sums[module].flow });
        m_sums[module] = {};
      }
      m_haveSum[word] = 0;
    }
    m_haveWord[i] = 0;
  }
}

const std::vector<VirtualModuleEdges::Link>& VirtualModuleEdges::sumLinksFrom(std::size_t levelNumber, unsigned int module) const
{
  // The links come in the order they are added up in
  const Level& level = m_levels[levelNumber - 1];
  const auto add = [&](unsigned int target, double flow) {
    const unsigned int targetModule = level.moduleOf[target];
    if (targetModule != module)
      level.sums.add(targetModule, flow);
  };
  for (const unsigned int node : rowOf(level.nodes, level.start, module)) {
    if (levelNumber == 1) {
      m_leafEdges.forEachLinkFrom(node, add);
    } else {
      for (const Link& link : sumLinksFrom(levelNumber - 1, node))
        add(link.node, link.flow);
    }
  }
  level.sums.moveTo(level.links);
  return level.links;
}

const std::vector<VirtualModuleEdges::Link>& VirtualModuleEdges::sumLinksTo(std::size_t levelNumber, unsigned int module) const
{
  const Level& level = m_levels[levelNumber - 1];
  level.terms.clear();
  for (const unsigned int node : rowOf(level.nodes, level.start, module)) {
    const auto add = [&](unsigned int source, double flow) {
      const unsigned int sourceModule = level.moduleOf[source];
      if (sourceModule == module)
        return;
      level.sums.add(sourceModule, flow);
      level.terms.push_back({ sourceModule, source, node, flow });
    };
    if (levelNumber == 1) {
      m_leafEdges.forEachLinkTo(node, m_leafScratch, add);
    } else {
      for (const Link& link : sumLinksTo(levelNumber - 1, node))
        add(link.node, link.flow);
    }
  }
  sumInOrder(level);
  level.sums.moveTo(level.links);
  return level.links;
}

// The links from a module are added up by source node in the order of the network, and then by
// target id. The same flow at the other end takes the same order, as each addition rounds. A sum
// of two terms is the same either way.
void VirtualModuleEdges::sumInOrder(const Level& level)
{
  // Place the terms of each sum next to each other. Then most sorts are of a few terms.
  auto& groups = level.groups;
  groups.clear();
  std::size_t numParts = 0;
  for (const Term& term : level.terms) {
    Sum& sum = level.sums[term.module];
    if (sum.numTerms < 3 || sum.partsEnd != 0)
      continue;
    groups.push_back(term.module);
    numParts += sum.numTerms;
    sum.partsEnd = static_cast<unsigned int>(numParts);
  }
  if (groups.empty())
    return;

  auto& parts = level.parts;
  if (parts.size() < numParts)
    parts.resize(numParts);
  for (const Term& term : level.terms) {
    Sum& sum = level.sums[term.module];
    if (sum.numTerms >= 3)
      parts[--sum.partsEnd] = { (std::uint64_t { level.placeOf(term.source) } << 32) | term.target, term.flow };
  }

  auto part = parts.begin();
  for (const unsigned int module : groups) {
    Sum& sum = level.sums[module];
    const auto end = part + sum.numTerms;
    std::sort(part, end, [](const Part& a, const Part& b) { return a.order < b.order; });
    sum.flow = part->flow;
    for (++part; part != end; ++part)
      sum.flow += part->flow;
  }
}

EdgeRange VirtualModuleEdges::toEdges(const std::vector<Link>& links, Scratch& scratch, unsigned int numEdges) const
{
  if (links.size() != numEdges)
    throw std::logic_error("The edges made for a module do not match its degree");
  if (scratch.edges.size() < numEdges)
    scratch.edges.resize(numEdges);
  std::transform(links.begin(), links.end(), scratch.edges.begin(), [this](const Link& link) { return InfoEdge { m_modules[link.node], link.flow }; });
  return { scratch.edges.data(), scratch.edges.data() + numEdges };
}

EdgeRange VirtualModuleEdges::outEdges(const InfoNode& module, Scratch& scratch) const
{
  return toEdges(sumLinksFrom(m_levels.size(), idOf(module)), scratch, m_degrees.out[idOf(module)]);
}

EdgeRange VirtualModuleEdges::inEdges(const InfoNode& module, Scratch& scratch) const
{
  return toEdges(sumLinksTo(m_levels.size(), idOf(module)), scratch, m_degrees.in[idOf(module)]);
}

void VirtualModuleEdges::store()
{
  const auto numModules = static_cast<unsigned int>(m_modules.size());
  std::vector<InfoEdge*> nextInEdge(numModules);
  for (unsigned int m = 0; m < numModules; ++m) {
    m_modules[m]->makeEdges(m_degrees.out[m], m_degrees.in[m]);
    nextInEdge[m] = m_modules[m]->inEdges().begin();
  }
  for (unsigned int m = 0; m < numModules; ++m) {
    InfoEdge* outEdge = m_modules[m]->outEdges().begin();
    for (const Link& link : sumLinksFrom(m_levels.size(), m)) {
      *outEdge++ = { m_modules[link.node], link.flow };
      *nextInEdge[link.node]++ = { m_modules[m], link.flow };
    }
  }
  for (InfoNode* module : m_modules)
    module->stateId = 0;
  m_modules.clear();
}

} // namespace infomap
