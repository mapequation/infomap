/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InfomapIterator.h"
#include "../InfoNode.h"
#include "../ModuleTree.h"
#include <cmath>
#include <utility> // std::pair

namespace infomap {

InfomapIterator::InfomapIterator(const ModuleTree& tree, int moduleIndexLevel)
    : m_tree(&tree), m_current(&tree.root()), m_moduleIndexLevel(moduleIndexLevel)
{
  read();
}

void InfomapIterator::read() noexcept
{
  if (m_current != nullptr)
    m_node = ResultNode(*m_current, *m_tree);
}

void InfomapIterator::step() noexcept
{
  const InfoNode* current = m_current;

  if (current->firstChild()) {
    m_current = current->firstChild();
    ++m_depth;
    m_path.push_back(1);
    return;
  }

  // Current node is a leaf
  // Presupposes that the next pointer can't reach out from the current parent.
  while (!current->next()) {
    if (current->owner()) {
      current = current->owner();
    } else {
      current = current->parent(); // null if no children in first place
      if (current) {
        --m_depth;
        m_path.pop_back();
      }
    }
    if (!current || current == &m_tree->root()) { // Check if back to beginning
      m_current = nullptr;
      return;
    }
  }
  m_current = current->next();

  if (!m_current->isLeaf() && (static_cast<unsigned int>(m_moduleIndexLevel) >= m_depth)) {
    ++m_moduleIndex;
  }

  ++m_path.back();
}

double InfomapIterator::modularCentrality() const noexcept
{
  if (m_node.isRoot()) {
    // The root node has no modular centrality
    return 0.0;
  }

  const auto p_m = m_node.parent()->data.flow;
  const auto p_u = m_node.data.flow;
  const auto p_diff = p_m - p_u;

  if (p_diff > 0.0) {
    return -p_diff * std::log2(p_diff / p_m);
  }

  return 0.0;
}

// -------------------------------------
// InfomapIteratorPhysical
// -------------------------------------

void InfomapIteratorPhysical::step() noexcept
{
  if (m_physNodes != nullptr) {
    // Go over physical nodes instead of leaf state nodes
    ++m_physIter;
    if (m_physIter != m_physNodes->end()) {
      ++m_path.back();
      m_current = &m_physIter->second.treeNode();
      return;
    }
    // Go on after the leaf nodes. Copies of this may still be at the physical nodes.
    m_physNodes = nullptr;
    InfomapIterator::operator=(m_afterLeafNodes);
    return;
  }

  InfomapIterator::step();
  if (isEnd() || !m_current->isLeaf())
    return;

  // At the first leaf node of a module, gather all of them by physical node
  InfomapIterator::read();
  InfomapIterator leafNode = *this;
  m_physNodes = std::make_shared<PhysNodes>();
  for (; !leafNode.isEnd() && leafNode->isLeaf(); ++leafNode)
    m_physNodes->emplace(leafNode->physicalId, *leafNode).first->second.addStateNode(*leafNode);
  m_afterLeafNodes = std::move(leafNode);
  m_physIter = m_physNodes->begin();
  m_current = &m_physIter->second.treeNode();
}

void InfomapIteratorPhysical::read() noexcept
{
  if (m_physNodes != nullptr)
    m_node = m_physIter->second;
  else
    InfomapIterator::read();
}

// -------------------------------------
// InfomapParentIterator
// -------------------------------------

InfomapParentIterator& InfomapParentIterator::operator++() noexcept
{
  m_current = m_current->parent();
  if (m_current != nullptr && m_current->owner() != nullptr) {
    m_current = m_current->owner();
  }
  return *this;
}

} // namespace infomap
