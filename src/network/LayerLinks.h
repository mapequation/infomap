/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LAYER_LINKS_H_
#define LAYER_LINKS_H_

#include "CsrLinks.h"

#include <vector>

namespace infomap {

/**
 * The links within one layer of a multilayer network, between physical nodes.
 *
 * Links are added one by one in any order. build() then puts them in sorted rows, with
 * parallel links summed, and the layer is read by the index of a node among its nodes.
 */
class LayerLinks {
public:
  static constexpr unsigned int noNode = 0xffffffffu;

  // Returns false for a link without weight, which is ignored
  bool add(unsigned int sourceId, unsigned int targetId, double weight);

  // Adds all links of another layer
  void add(LayerLinks other);

  // Does nothing if no link was added since the last time
  void build();

  // The same links with the opposite of each one added, and summed into the link that is
  // there already if any. A self-link has no opposite. The links have to be built.
  LayerLinks withOppositeLinks() const;

  // --- Read, after build() ---
  unsigned int numNodes() const { return static_cast<unsigned int>(m_nodeIds.size()); }
  // Physical ids, ascending
  const std::vector<unsigned int>& nodeIds() const { return m_nodeIds; }
  unsigned int nodeId(unsigned int node) const { return m_nodeIds[node]; }
  // The index of a physical node, or noNode if it has no link in the layer
  unsigned int find(unsigned int physicalId) const;

  const CsrLinks& rows() const { return m_rows; }
  double outWeight(unsigned int node) const { return m_outWeights[node]; }
  bool hasLink(unsigned int source, unsigned int target) const;

private:
  // Take the links out of the rows, to build them again together with the ones added next
  void reopen();

  std::vector<LinkTriple> m_added; // by physical id, in the order they came
  std::vector<unsigned int> m_nodeIds;
  CsrLinks m_rows;
  // Summed in the order the links came. Another order can round differently.
  std::vector<double> m_outWeights;
};

} // namespace infomap

#endif // LAYER_LINKS_H_
