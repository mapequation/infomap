/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ReleasedLeafNodes.h"
#include "ColumnarLevel.h"
#include "LeafLevelEdges.h"
#include "ModuleTree.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace infomap {

namespace {

  bool teleports(const InfoNode* node) { return node->data.teleportFlow != 0.0 || node->data.teleportWeight != 0.0; }

} // namespace

bool ReleasedLeafNodes::supports(const ModuleTree& tree) noexcept
{
  const auto& nodes = tree.leafNodes();
  return tree.leafLevelEdges() != nullptr && !tree.haveModules() && !tree.haveCollapsedModules()
      && std::none_of(nodes.begin(), nodes.end(), [](const InfoNode* node) { return node->haveExtras(); });
}

bool ReleasedLeafNodes::isWorthwhile(const ModuleTree& tree) noexcept
{
  constexpr std::size_t largestKeptBlock = std::size_t { 32 } << 20;
  return tree.leafNodes().size() * sizeof(InfoNode) > largestKeptBlock;
}

ReleasedLeafNodes::ReleasedLeafNodes(ModuleTree& tree)
    : m_tree(tree), m_level(tree.leafLevelEdges()->level())
{
  const auto& nodes = tree.leafNodes();
  m_ids.reserve(nodes.size());
  for (const InfoNode* node : nodes)
    m_ids.push_back({ node->stateId, node->physicalId, node->layerId, node->dangling });
  if (std::any_of(nodes.begin(), nodes.end(), teleports)) {
    m_teleportation.reserve(nodes.size());
    for (const InfoNode* node : nodes)
      m_teleportation.push_back({ node->data.teleportFlow, node->data.teleportWeight });
  }
  if (std::any_of(nodes.begin(), nodes.end(), [](const InfoNode* node) { return !node->objectiveData.empty(); })) {
    m_objectiveData.reserve(nodes.size());
    for (InfoNode* node : nodes)
      m_objectiveData.push_back(std::move(node->objectiveData));
  }
  tree.releaseLeafNodes();
}

ReleasedLeafNodes::~ReleasedLeafNodes()
{
  try {
    restore();
  } catch (...) {
    // The error that ended the search is on its way already
  }
}

void ReleasedLeafNodes::restore()
{
  if (m_level == nullptr)
    return;
  const auto level = std::exchange(m_level, nullptr);
  try {
    makeNodes(level);
  } catch (...) {
    m_tree.releaseLeafNodes(); // Not a tree with some of them
    throw;
  }
}

void ReleasedLeafNodes::makeNodes(const std::shared_ptr<const ColumnarLevel>& level)
{
  m_tree.reserveLeafNodes(m_ids.size());
  for (std::size_t i = 0; i < m_ids.size(); ++i) {
    const Ids& ids = m_ids[i];
    InfoNode& node = m_tree.addLeafNode(m_tree.makeNode(level->flow[i], ids.state, ids.physical, ids.layer));
    node.data.enterFlow = level->enter[i];
    node.data.exitFlow = level->exit[i];
    node.dangling = ids.isDangling;
    if (!m_teleportation.empty()) {
      node.data.teleportFlow = m_teleportation[i].flow;
      node.data.teleportWeight = m_teleportation[i].weight;
    }
    if (!m_objectiveData.empty())
      node.objectiveData = std::move(m_objectiveData[i]);
  }
  m_tree.useLeafLevelEdges(level);
}

} // namespace infomap
