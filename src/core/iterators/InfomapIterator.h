/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOMAP_ITERATOR_H_
#define INFOMAP_ITERATOR_H_

#include "../ResultNode.h"

#include <cstddef>
#include <iterator>
#include <map>
#include <memory>
#include <vector>

namespace infomap {

class InfoNode;

/**
 * Goes over all nodes of a tree depth first, each module before what is in it. It knows the path to
 * its node and the number of its module.
 *
 * A default-constructed iterator is the end of any tree, so a standard algorithm takes
 * im.iterLeafNodes() and InfomapLeafIterator(). A loop can ask for isEnd() instead.
 *
 * It presupposes that the next pointer of a node can't reach a node with a different parent.
 */
class InfomapIterator {
public:
  // Not a forward iterator, as the node lives in the iterator
  using iterator_category = std::input_iterator_tag;
  using value_type = ResultNode;
  using difference_type = std::ptrdiff_t;
  using pointer = const ResultNode*;
  using reference = const ResultNode&;

  InfomapIterator() = default;

  // From the root
  explicit InfomapIterator(const ModuleTree& tree, int moduleIndexLevel = -1);

  // Null at the end. The node is valid until the next step.
  const ResultNode* current() const noexcept { return m_current != nullptr ? &m_node : nullptr; }

  const ResultNode& operator*() const noexcept { return m_node; }

  const ResultNode* operator->() const noexcept { return &m_node; }

  bool operator==(const InfomapIterator& other) const noexcept { return m_current == other.m_current; }

  bool operator!=(const InfomapIterator& other) const noexcept { return m_current != other.m_current; }

  InfomapIterator& operator++() noexcept
  {
    step();
    read();
    return *this;
  }

  InfomapIterator operator++(int) noexcept
  {
    InfomapIterator copy(*this);
    ++(*this);
    return copy;
  }

  const std::vector<unsigned int>& path() const noexcept { return m_path; }

  unsigned int moduleIndex() const noexcept { return m_moduleIndex; }

  unsigned int moduleId() const noexcept { return m_moduleIndex + 1; }

  unsigned int childIndex() const noexcept { return m_path.empty() ? 0 : m_path.back() - 1; }

  unsigned int depth() const noexcept { return m_depth; }

  double modularCentrality() const noexcept;

  bool isEnd() const noexcept { return m_current == nullptr; }

protected:
  // A step is in two parts, so that a walk can pass nodes that it does not hand out without reading
  // them: go to the next node, and then read the one it stands at
  void step() noexcept;
  void read() noexcept;

  const ModuleTree* m_tree = nullptr;
  const InfoNode* m_current = nullptr; // Where it is in the tree
  int m_moduleIndexLevel = -1; // The deepest level whose modules the module index counts, -1 for all
  unsigned int m_moduleIndex = 0;
  std::vector<unsigned int> m_path; // The tree path to current node (indexing starting from one!)
  unsigned int m_depth = 0;
  ResultNode m_node; // What it hands out
};

/**
 * Goes over the whole tree, with the state nodes of a physical node in the same leaf module as one
 * leaf. It makes those leaves when it enters the module, and does not change the tree.
 */
class InfomapIteratorPhysical : public InfomapIterator {
public:
  InfomapIteratorPhysical() = default;

  explicit InfomapIteratorPhysical(const ModuleTree& tree, int moduleIndexLevel = -1)
      : InfomapIterator(tree, moduleIndexLevel) {}

  InfomapIteratorPhysical& operator++() noexcept
  {
    step();
    read();
    return *this;
  }

  InfomapIteratorPhysical operator++(int) noexcept
  {
    InfomapIteratorPhysical copy(*this);
    ++(*this);
    return copy;
  }

protected:
  void step() noexcept;
  void read() noexcept;

private:
  using PhysNodes = std::map<unsigned int, ResultNode>;
  // Of the module that it is in. Shared, so that a copy goes on over the same nodes.
  std::shared_ptr<PhysNodes> m_physNodes;
  PhysNodes::iterator m_physIter;
  InfomapIterator m_afterLeafNodes; // Where to go on after them
};

/**
 * Goes over the nodes of another walk that a filter takes. The type tells which those are, so
 * nothing is looked up at run time. As a plain `Iterator` it stands at the same node and goes on
 * over all of them.
 */
template <typename Iterator, typename Filter>
class FilteredIterator : public Iterator {
public:
  FilteredIterator() = default;

  // From the first node that the filter takes
  explicit FilteredIterator(const ModuleTree& tree, int moduleIndexLevel = -1)
      : Iterator(tree, moduleIndexLevel) { passUnwanted(); }

  FilteredIterator& operator++() noexcept
  {
    this->step();
    passUnwanted();
    return *this;
  }

  FilteredIterator operator++(int) noexcept
  {
    FilteredIterator copy(*this);
    ++(*this);
    return copy;
  }

private:
  void passUnwanted() noexcept
  {
    while (!this->isEnd() && !Filter()(*this->m_current))
      this->step();
    this->read();
  }
};

namespace detail {
  struct IsModule {
    bool operator()(const InfoNode& node) const noexcept { return !node.isLeaf(); }
  };
  struct IsLeafModule {
    bool operator()(const InfoNode& node) const noexcept { return node.isLeafModule(); }
  };
  struct IsLeaf {
    bool operator()(const InfoNode& node) const noexcept { return node.isLeaf(); }
  };
} // namespace detail

using InfomapModuleIterator = FilteredIterator<InfomapIterator, detail::IsModule>;
using InfomapLeafModuleIterator = FilteredIterator<InfomapIterator, detail::IsLeafModule>;
using InfomapLeafIterator = FilteredIterator<InfomapIterator, detail::IsLeaf>;
using InfomapLeafIteratorPhysical = FilteredIterator<InfomapIteratorPhysical, detail::IsLeaf>;

/**
 * Iterate parent by parent until it is nullptr
 */
class InfomapParentIterator {
public:
  using iterator_category = std::forward_iterator_tag;
  using value_type = InfoNode;
  using difference_type = std::ptrdiff_t;
  using pointer = InfoNode*;
  using reference = InfoNode&;

  InfomapParentIterator() = default;

  InfomapParentIterator(InfoNode* nodePointer) : m_current(nodePointer) {}

  InfoNode* current() noexcept { return m_current; }

  const InfoNode* current() const noexcept { return m_current; }

  // As with a pointer, a const iterator can still change its node
  InfoNode& operator*() const noexcept { return *m_current; }

  InfoNode* operator->() const noexcept { return m_current; }

  bool operator==(const InfomapParentIterator& other) const noexcept { return m_current == other.m_current; }

  bool operator!=(const InfomapParentIterator& other) const noexcept { return m_current != other.m_current; }

  InfomapParentIterator& operator++() noexcept;

  InfomapParentIterator operator++(int) noexcept
  {
    InfomapParentIterator copy(*this);
    ++(*this);
    return copy;
  }

  bool isEnd() const noexcept { return m_current == nullptr; }

private:
  InfoNode* m_current = nullptr;
};

} // namespace infomap

#endif // INFOMAP_ITERATOR_H_
