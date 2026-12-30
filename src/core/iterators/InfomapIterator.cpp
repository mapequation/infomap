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

InfomapIterator& InfomapIterator::operator++() noexcept
{
  step();
  read();
  return *this;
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
// InfomapModuleIterator
// -------------------------------------

InfomapModuleIterator& InfomapModuleIterator::operator++() noexcept
{
  step();
  while (!isEnd() && m_current->isLeaf())
    step();
  read();
  return *this;
}

// -------------------------------------
// InfomapLeafModuleIterator
// -------------------------------------

void InfomapLeafModuleIterator::init() noexcept
{
  while (!isEnd() && !m_current->isLeafModule())
    step();
  read();
}

InfomapLeafModuleIterator& InfomapLeafModuleIterator::operator++() noexcept
{
  step();
  init();
  return *this;
}

// -------------------------------------
// InfomapLeafIterator
// -------------------------------------

void InfomapLeafIterator::init() noexcept
{
  while (!isEnd() && !m_current->isLeaf())
    step();
  read();
}

InfomapLeafIterator& InfomapLeafIterator::operator++() noexcept
{
  step();
  init();
  return *this;
}

// -------------------------------------
// InfomapIteratorPhysical
// -------------------------------------

void InfomapIteratorPhysical::readPhysicalNode()
{
  m_node = m_physIter->second;
  m_current = &m_node.treeNode();
}

InfomapIteratorPhysical& InfomapIteratorPhysical::operator++() noexcept
{
  if (m_physNodes != nullptr) {
    // Iterate physical nodes instead of leaf state nodes
    ++m_physIter;
    if (m_physIter != m_physNodes->end()) {
      ++m_path.back();
      readPhysicalNode();
      return *this;
    }
    // Go on after the leaf nodes. Copies of this may still be at the physical nodes.
    m_physNodes = nullptr;
    InfomapIterator::operator=(m_oldIter);
    return *this;
  }

  // Iterate modules
  InfomapIterator::operator++();
  if (isEnd() || !m_current->isLeaf())
    return *this;

  // At the first leaf node of a module, gather all of them by physical node
  InfomapIterator afterLeafNodes = *this;
  m_physNodes = std::make_shared<PhysNodes>();
  for (; !afterLeafNodes.isEnd() && afterLeafNodes->isLeaf(); ++afterLeafNodes)
    m_physNodes->emplace(afterLeafNodes->physicalId, *afterLeafNodes).first->second.addStateNode(*afterLeafNodes);
  m_oldIter = std::move(afterLeafNodes);
  m_physIter = m_physNodes->begin();
  readPhysicalNode();
  return *this;
}

// -------------------------------------
// InfomapLeafIteratorPhysical
// -------------------------------------

void InfomapLeafIteratorPhysical::init() noexcept
{
  while (!isEnd() && !m_current->isLeaf()) {
    InfomapIteratorPhysical::operator++();
  }
}

InfomapLeafIteratorPhysical& InfomapLeafIteratorPhysical::operator++() noexcept
{
  InfomapIteratorPhysical::operator++();
  init();
  return *this;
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
