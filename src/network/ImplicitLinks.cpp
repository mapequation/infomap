/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ImplicitLinks.h"
#include <cstddef>
#include <limits>
#include <numeric>
#include <utility>

namespace infomap {

void ImplicitLinks::finalize(const std::vector<unsigned int>& nodeIds)
{
  const auto numNodes = static_cast<unsigned int>(nodeIds.size());
  const NodeIndexer indexOf(nodeIds);

  intraScale.assign(numNodes, 0.0);
  relaxScale.assign(numNodes, 0.0);
  intraFlowScale.assign(numNodes, 0.0);
  relaxFlowScale.assign(numNodes, 0.0);
  for (const auto& scale : build->nodeScales) {
    const unsigned int index = indexOf(scale.id);
    intraScale[index] = scale.intraScale;
    relaxScale[index] = scale.relaxScale;
  }

  groupOfNode.assign(numNodes, 0);
  groupNodesByPhysicalNode(build->nodeGroups, indexOf);
  sortIntraLinks(build->intraLinks, indexOf);
  build.reset();

  sumIntraWeights();
  sortLinksByGroup();
  sortLinksByTarget();
}

// Group the state nodes by physical node, each group by ascending index
void ImplicitLinks::groupNodesByPhysicalNode(const std::vector<Build::NodeGroup>& nodeGroups, const NodeIndexer& indexOf)
{
  const unsigned int numNodes = this->numNodes();
  const unsigned int noGroup = std::numeric_limits<unsigned int>::max();
  std::vector<std::pair<unsigned int, unsigned int>> physIdAndIndex;
  physIdAndIndex.reserve(nodeGroups.size());
  for (const auto& nodeGroup : nodeGroups) {
    physIdAndIndex.emplace_back(nodeGroup.physId, indexOf(nodeGroup.id));
  }
  std::sort(physIdAndIndex.begin(), physIdAndIndex.end());
  groupOfNode.assign(numNodes, noGroup);
  groupOffsets.clear();
  groupNodes.clear();
  groupNodes.reserve(numNodes);
  for (std::size_t i = 0; i < physIdAndIndex.size(); ++i) {
    if (i == 0 || physIdAndIndex[i].first != physIdAndIndex[i - 1].first) {
      groupOffsets.push_back(static_cast<unsigned int>(groupNodes.size()));
    }
    groupOfNode[physIdAndIndex[i].second] = static_cast<unsigned int>(groupOffsets.size()) - 1;
    groupNodes.push_back(physIdAndIndex[i].second);
  }
  for (unsigned int i = 0; i < numNodes; ++i) {
    if (groupOfNode[i] == noGroup) {
      groupOfNode[i] = static_cast<unsigned int>(groupOffsets.size());
      groupOffsets.push_back(static_cast<unsigned int>(groupNodes.size()));
      groupNodes.push_back(i);
    }
  }
  groupOffsets.push_back(static_cast<unsigned int>(groupNodes.size()));
}

// The intra-layer links by source index, each row sorted by target index
void ImplicitLinks::sortIntraLinks(const std::vector<LinkTriple>& intraLinks, const NodeIndexer& indexOf)
{
  const unsigned int numNodes = this->numNodes();
  const std::size_t numIntraLinks = intraLinks.size();
  offsets.assign(numNodes + 1, 0);
  std::vector<unsigned int> sourceIndex(numIntraLinks);
  for (std::size_t i = 0; i < numIntraLinks; ++i) {
    sourceIndex[i] = indexOf(intraLinks[i].source);
    ++offsets[sourceIndex[i] + 1];
  }
  std::partial_sum(offsets.begin(), offsets.end(), offsets.begin());
  std::vector<std::pair<unsigned int, double>> rows(numIntraLinks);
  {
    std::vector<unsigned int> next(offsets.begin(), offsets.end() - 1);
    for (std::size_t i = 0; i < numIntraLinks; ++i) {
      rows[next[sourceIndex[i]]++] = { indexOf(intraLinks[i].target), intraLinks[i].weight };
    }
  }
  targets.resize(numIntraLinks);
  weights.resize(numIntraLinks);
  for (unsigned int s = 0; s < numNodes; ++s) {
    std::sort(rows.begin() + offsets[s], rows.begin() + offsets[s + 1]);
  }
  for (std::size_t i = 0; i < numIntraLinks; ++i) {
    targets[i] = rows[i].first;
    weights[i] = rows[i].second;
  }
}

// The sums the scales apply to, here once for the flow and for every total
void ImplicitLinks::sumIntraWeights()
{
  const unsigned int numNodes = this->numNodes();
  const unsigned int numGroups = this->numGroups();
  intraWeight.assign(numNodes, 0.0);
  groupWeight.assign(numGroups, 0.0);
  groupIntraDegree.assign(numGroups, 0);
  for (unsigned int group = 0; group < numGroups; ++group) {
    for (const auto u : rowOf(groupNodes, groupOffsets, group)) {
      const auto rowWeights = rowOf(weights, offsets, u);
      intraWeight[u] = std::accumulate(rowWeights.begin(), rowWeights.end(), 0.0);
      groupWeight[group] += intraWeight[u];
      groupIntraDegree[group] += intraDegree(u);
    }
  }
}

// The intra-layer links by physical node, sorted by target: every target belongs to one layer
// and so to one state node of the physical node, which makes the order unique
void ImplicitLinks::sortLinksByGroup()
{
  const unsigned int numGroups = this->numGroups();
  groupLinkOffsets.assign(numGroups + 1, 0);
  std::partial_sum(groupIntraDegree.begin(), groupIntraDegree.end(), groupLinkOffsets.begin() + 1);
  groupLinkSources.resize(targets.size());
  groupLinkTargets.resize(targets.size());
  groupLinkWeights.resize(targets.size());
  struct GroupLink {
    unsigned int target;
    unsigned int source;
    double weight;
  };
  std::vector<GroupLink> groupLinks;
  for (unsigned int group = 0; group < numGroups; ++group) {
    groupLinks.clear();
    for (const auto u : rowOf(groupNodes, groupOffsets, group)) {
      for (const auto e : rowPositions(offsets, u)) {
        groupLinks.push_back({ targets[e], u, weights[e] });
      }
    }
    std::sort(groupLinks.begin(), groupLinks.end(), [](const GroupLink& a, const GroupLink& b) { return a.target < b.target; });
    unsigned int next = groupLinkOffsets[group];
    for (const auto& link : groupLinks) {
      groupLinkSources[next] = link.source;
      groupLinkTargets[next] = link.target;
      groupLinkWeights[next] = link.weight;
      ++next;
    }
  }
}

// The intra-layer links by target, sorted by source: the sources are visited in ascending order
void ImplicitLinks::sortLinksByTarget()
{
  const unsigned int numNodes = this->numNodes();
  inOffsets.assign(numNodes + 1, 0);
  for (const unsigned int target : targets)
    ++inOffsets[target + 1];
  std::partial_sum(inOffsets.begin(), inOffsets.end(), inOffsets.begin());
  inSources.resize(targets.size());
  inWeights.resize(targets.size());
  std::vector<unsigned int> next(inOffsets.begin(), inOffsets.end() - 1);
  for (unsigned int u = 0; u < numNodes; ++u) {
    for (const auto e : rowPositions(offsets, u)) {
      const unsigned int position = next[targets[e]]++;
      inSources[position] = u;
      inWeights[position] = weights[e];
    }
  }

  isSymmetric = inOffsets == offsets && inSources == targets && inWeights == weights;
  if (isSymmetric) {
    std::vector<unsigned int>().swap(inOffsets);
    std::vector<unsigned int>().swap(inSources);
    std::vector<double>().swap(inWeights);
  }
}

} // namespace infomap
