/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ResultNode.h"
#include "LeafIds.h"
#include "ModuleTree.h"

namespace infomap {

ResultNode::ResultNode(const InfoNode& node, const ModuleTree& tree) : data(tree.flowOf(node)), m_node(&node), m_childDegree(node.childDegree()), m_isLeafModule(node.isLeafModule()), m_isRoot(node.isRoot())
{
  if (!isLeaf())
    return;
  m_metaData = tree.extras(node).metaData;
  const LeafIds& ids = tree.leafIds();
  stateId = ids.stateId(node.number);
  physicalId = ids.physicalId(node.number);
  layerId = ids.layerId(node.number);
}

unsigned int ResultNode::getMetaData(unsigned int dimension) const noexcept
{
  if (dimension >= m_metaData.size() || m_metaData[dimension] < 0)
    return 0;
  return static_cast<unsigned int>(m_metaData[dimension]);
}

void ResultNode::addStateNode(const ResultNode& stateNode)
{
  if (!m_stateNodes.empty())
    data += stateNode.data;
  m_stateNodes.push_back(stateNode.stateId);
}

} // namespace infomap
