/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RESULT_NODE_H_
#define RESULT_NODE_H_

#include "FlowData.h"
#include "InfoNode.h"

#include <vector>

namespace infomap {

class ModuleTree;

/**
 * A node of a tree as the output and the interfaces read it, with its ids in the network.
 *
 * The nodes of the tree have only what the search needs, and the ids are in lists beside them. This
 * is a copy of what belongs to one node. It can also stand for a physical node, with the flow of
 * all its state nodes in a module.
 */
class ResultNode {
public:
  FlowData data;
  unsigned int stateId = 0; // Unique state node id for the leaf nodes, and 0 for modules
  unsigned int physicalId = 0; // Equals stateId on first-order networks, otherwise can be non-unique
  unsigned int layerId = 0; // Layer id for multilayer networks

  ResultNode() = default;
  ResultNode(const InfoNode& node, const ModuleTree& tree);

  // The node in the tree. For a physical node, its first state node there.
  const InfoNode& treeNode() const noexcept { return *m_node; }
  ModuleNode* parent() const noexcept { return m_node->parent(); }

  unsigned int childDegree() const noexcept { return m_childDegree; }
  bool isLeaf() const noexcept { return m_childDegree == 0; }
  bool isLeafModule() const noexcept { return m_isLeafModule; }
  bool isRoot() const noexcept { return m_isRoot; }

  // The category on each dimension, for a leaf node on networks with meta data
  const std::vector<int>& metaData() const noexcept { return m_metaData; }

  // The meta data on one dimension, and 0 if there is none
  unsigned int getMetaData(unsigned int dimension = 0) const noexcept;

  // The ids of the state nodes that a physical node stands for. Empty for other nodes.
  const std::vector<unsigned int>& stateNodes() const noexcept { return m_stateNodes; }

  // Let it stand for one more state node, with that flow. The enter and exit flow then also have
  // the flow between the state nodes.
  void addStateNode(const ResultNode& stateNode);

private:
  const InfoNode* m_node = nullptr;
  unsigned int m_childDegree = 0;
  bool m_isLeafModule = false;
  bool m_isRoot = false;
  std::vector<int> m_metaData;
  std::vector<unsigned int> m_stateNodes;
};

} // namespace infomap

#endif // RESULT_NODE_H_
