/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef IMPLICIT_LINKS_H_
#define IMPLICIT_LINKS_H_

#include "CsrLinks.h"
#include "../utils/Range.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

namespace infomap {

// The links of a multilayer network with relaxation between layers, in factored
// form. A state node relaxes to the neighbours its physical node has in every
// layer, so listing those links takes the number of intra-layer links times the
// number of layers, while all links from one state node share two factors: its
// link to the target of an intra-layer link u -> t, where u is a state node of the
// same physical node, has weight (relaxScale + intraScale) * weight(u -> t) if u is
// the state node itself and relaxScale * weight(u -> t) otherwise. Its flow is the
// same expression with two flow scales, which the flow calculation makes. Only the
// intra-layer links are stored, and forEachLinkFrom() lists the links they stand for.
struct ImplicitLinks {
  // What Network enters, by state id. finalize() turns it into the arrays below and
  // releases it.
  struct Build {
    struct NodeScale {
      unsigned int id;
      double intraScale;
      double relaxScale;
    };
    struct NodeGroup {
      unsigned int physId;
      unsigned int id;
    };
    std::vector<LinkTriple> intraLinks;
    std::vector<NodeScale> nodeScales;
    std::vector<NodeGroup> nodeGroups;
  };
  std::unique_ptr<Build> build;

  // What gives the links their flow, as the scales below give them their weight. Per state
  // node index.
  struct FlowScales {
    std::vector<double> intra;
    std::vector<double> relax;
  };

  // The number of links the factored form stands for
  unsigned long long numLinks = 0;
  // Intra-layer links by source state node index, sorted by target index
  std::vector<unsigned int> offsets;
  std::vector<unsigned int> targets;
  std::vector<double> weights;
  // Per state node index
  std::vector<double> intraScale;
  std::vector<double> relaxScale;
  // The state nodes of each physical node, by ascending index. A state node that
  // belongs to no layer is a group of its own.
  std::vector<unsigned int> groupOfNode;
  std::vector<unsigned int> groupOffsets;
  std::vector<unsigned int> groupNodes;
  // The summed weight and the number of each state node's intra-layer links, and of
  // those of all state nodes of its physical node. All links from a state node share
  // its two scales, so whatever sums their weights or their flows takes the scales
  // times these sums.
  std::vector<double> intraWeight;
  std::vector<double> groupWeight;
  std::vector<unsigned int> groupIntraDegree;
  // The intra-layer links of each physical node's state nodes together, sorted by
  // target index: the targets a state node relaxes to, in the order its links are listed
  std::vector<unsigned int> groupLinkOffsets;
  std::vector<unsigned int> groupLinkSources;
  std::vector<unsigned int> groupLinkTargets;
  std::vector<double> groupLinkWeights;
  // Intra-layer links by target state node index, sorted by source index. In an undirected
  // network they are the same as those by source, and then those are kept for both: read them
  // from offsetsTo(), sourcesTo() and weightsTo().
  std::vector<unsigned int> inOffsets;
  std::vector<unsigned int> inSources;
  std::vector<double> inWeights;
  bool isSymmetric = false;

  const std::vector<unsigned int>& offsetsTo() const { return isSymmetric ? offsets : inOffsets; }
  const std::vector<unsigned int>& sourcesTo() const { return isSymmetric ? targets : inSources; }
  const std::vector<double>& weightsTo() const { return isSymmetric ? weights : inWeights; }

  unsigned int numNodes() const { return static_cast<unsigned int>(groupOfNode.size()); }
  unsigned int numGroups() const { return static_cast<unsigned int>(groupOffsets.size()) - 1; }
  unsigned int intraDegree(unsigned int node) const { return offsets[node + 1] - offsets[node]; }
  Range<const unsigned int*> intraTargets(unsigned int node) const { return rowOf(targets, offsets, node); }
  bool hasLinks(unsigned int node) const { return intraScale[node] != 0.0 || relaxScale[node] != 0.0; }
  // The number of links from the state node that the factored form stands for
  unsigned int outDegree(unsigned int node) const
  {
    if (relaxScale[node] == 0.0)
      return intraScale[node] == 0.0 ? 0 : intraDegree(node);
    return groupIntraDegree[groupOfNode[node]];
  }
  // The sum over the links from the state node of what its two scales give each link
  double sumFrom(unsigned int node, double relax, double intra) const
  {
    return relax * groupWeight[groupOfNode[node]] + intra * intraWeight[node];
  }
  // The summed weight and the summed flow of the links from the state node
  double outWeight(unsigned int node) const { return sumFrom(node, relaxScale[node], intraScale[node]); }
  double outFlow(unsigned int node, const FlowScales& flow) const { return sumFrom(node, flow.relax[node], flow.intra[node]); }
  // The weight of the link from the state node to itself, zero without one
  double selfLinkWeight(unsigned int node) const
  {
    const auto own = intraTargets(node);
    const auto* const self = std::lower_bound(own.begin(), own.end(), node);
    return self != own.end() && *self == node ? (relaxScale[node] + intraScale[node]) * weights[static_cast<std::size_t>(self - targets.data())] : 0.0;
  }

  // Call fn(target, weight) for each link from the state node, by ascending target
  template <typename Fn>
  void forEachLinkFrom(unsigned int s, Fn&& fn) const
  {
    forEachLinkFrom(s, 0.0, 0.0, [&](unsigned int target, double weight, double) { fn(target, weight); });
  }
  // Call fn(target, weight, flow) in the same order
  template <typename Fn>
  void forEachLinkFrom(unsigned int s, const FlowScales& flow, Fn&& fn) const
  {
    forEachLinkFrom(s, flow.relax[s], flow.intra[s], std::forward<Fn>(fn));
  }

  // Call fn(target, weight, flow) for each link from the state node to its own layer,
  // by ascending target. Those are its intra-layer links: the links it relaxes to end
  // in the other layers of its physical node.
  template <typename Fn>
  void forEachLayerLinkFrom(unsigned int s, const FlowScales& flow, Fn&& fn) const
  {
    const double own = relaxScale[s] + intraScale[s];
    const double ownFlow = flow.relax[s] + flow.intra[s];
    if (own == 0.0)
      return;
    for (const auto e : rowPositions(offsets, s))
      fn(targets[e], own * weights[e], ownFlow * weights[e]);
  }

  // Build the arrays from what was entered, for the nodes with these ids in ascending order
  void finalize(const std::vector<unsigned int>& nodeIds);

private:
  template <typename Fn>
  void forEachLinkFrom(unsigned int s, double relaxFlow, double intraFlow, Fn&& fn) const
  {
    const double relax = relaxScale[s];
    // Summed before scaling the weight, as the expansion to links of their own does
    const double own = relax + intraScale[s];
    const double ownFlow = relaxFlow + intraFlow;
    if (relax == 0.0) {
      // Without relaxation the state node follows the links of its own layer only
      if (own == 0.0)
        return;
      for (const auto e : rowPositions(offsets, s))
        fn(targets[e], own * weights[e], ownFlow * weights[e]);
      return;
    }
    // The scales of a link of another state node of the physical node, and of its own
    const double scales[2] = { relax, own };
    const double flowScales[2] = { relaxFlow, ownFlow };
    const unsigned int group = groupOfNode[s];
    for (const auto e : rowPositions(groupLinkOffsets, group)) {
      const unsigned int isOwn = groupLinkSources[e] == s ? 1 : 0;
      fn(groupLinkTargets[e], scales[isOwn] * groupLinkWeights[e], flowScales[isOwn] * groupLinkWeights[e]);
    }
  }

  void groupNodesByPhysicalNode(const std::vector<Build::NodeGroup>& nodeGroups, const NodeIndexer& indexOf);
  void sortIntraLinks(const std::vector<LinkTriple>& intraLinks, const NodeIndexer& indexOf);
  void sumIntraWeights();
  void sortLinksByGroup();
  void sortLinksByTarget();
};

} // namespace infomap

#endif // IMPLICIT_LINKS_H_
