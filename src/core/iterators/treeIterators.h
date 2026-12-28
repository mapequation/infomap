/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef TREE_ITERATORS_H_
#define TREE_ITERATORS_H_

#include <cstddef>
#include <iterator>
#include <vector>

namespace infomap {

/**
 * The types and the access to the current node that every iterator over the tree has.
 * The iterators presuppose that the next pointer of a node can't reach a node with a different parent.
 */
template <typename NodePointerType> // pointer or const pointer
class NodeIteratorBase {
public:
  using value_type = typename std::iterator_traits<NodePointerType>::value_type;
  using difference_type = typename std::iterator_traits<NodePointerType>::difference_type;
  using reference = typename std::iterator_traits<NodePointerType>::reference;
  using pointer = typename std::iterator_traits<NodePointerType>::pointer;

  pointer current() const { return m_current; }

  reference operator*() const { return *m_current; }

  pointer operator->() const { return m_current; }

  bool operator==(const NodeIteratorBase& rhs) const { return m_current == rhs.m_current; }

  bool operator!=(const NodeIteratorBase& rhs) const { return m_current != rhs.m_current; }

  bool isEnd() const { return m_current == nullptr; }

protected:
  NodeIteratorBase() = default;

  NodeIteratorBase(NodePointerType root, NodePointerType current) : m_root(root), m_current(current) {}

  NodePointerType m_root = nullptr;
  NodePointerType m_current = nullptr;
};

/**
 * Child iterator.
 */
template <typename NodePointerType>
class ChildIterator : public NodeIteratorBase<NodePointerType> {
  using Base = NodeIteratorBase<NodePointerType>;
  using Base::m_current;
  using Base::m_root;

public:
  using iterator_category = std::bidirectional_iterator_tag;

  ChildIterator() = default;

  ChildIterator(NodePointerType parent) : Base(parent, parent == nullptr ? nullptr : parent->firstChild()) {}

  ChildIterator& operator++()
  {
    moveTo(m_current->next());
    return *this;
  }

  ChildIterator operator++(int)
  {
    ChildIterator copy(*this);
    ++(*this);
    return copy;
  }

  ChildIterator& operator--()
  {
    moveTo(m_current->previous());
    return *this;
  }

  ChildIterator operator--(int)
  {
    ChildIterator copy(*this);
    --(*this);
    return copy;
  }

private:
  void moveTo(NodePointerType sibling)
  {
    m_current = sibling != nullptr && sibling->parent() == m_root ? sibling : nullptr;
  }
};

/**
 * Pre processing depth first iterator
 */
template <typename NodePointerType>
class TreeIterator : public NodeIteratorBase<NodePointerType> {
  using Base = NodeIteratorBase<NodePointerType>;
  using Base::m_current;
  using Base::m_root;

  int m_moduleIndexLevel = -1;
  unsigned int m_moduleIndex = 0;
  std::vector<unsigned int> m_path; // The child index path to current node
  unsigned int m_depth = 0;

public:
  using iterator_category = std::forward_iterator_tag;

  TreeIterator() = default;

  TreeIterator(NodePointerType root, int moduleIndexLevel = -1) : Base(root, root), m_moduleIndexLevel(moduleIndexLevel) {}

  const std::vector<unsigned int>& path() const { return m_path; }

  unsigned int moduleIndex() const { return m_moduleIndex; }

  unsigned int depth() const { return m_depth; }

  TreeIterator& operator++()
  {
    NodePointerType curr = m_current;
    if (curr->firstChild() != nullptr) {
      m_current = curr->firstChild();
      ++m_depth;
      m_path.push_back(0);
      return *this;
    }

    // Current node is a leaf
    if (curr == m_root) {
      m_current = nullptr;
      return *this;
    }
    while (curr->next() == nullptr) {
      if (curr->parent() != nullptr) {
        curr = curr->parent();
        --m_depth;
        m_path.pop_back();
        if (curr != m_root && countsModule(*curr))
          ++m_moduleIndex;
      } else {
        curr = curr->owner(); // null also if no children in first place
      }
      if (curr == m_root || curr == nullptr) {
        m_current = nullptr;
        return *this;
      }
    }
    m_current = curr->next();
    ++m_path.back();
    return *this;
  }

  TreeIterator operator++(int)
  {
    TreeIterator copy(*this);
    ++(*this);
    return copy;
  }

private:
  // Whether the module index counts the module that the iterator is leaving
  bool countsModule(typename Base::reference module) const
  {
    return m_moduleIndexLevel < 0 ? module.isLeafModule() : static_cast<unsigned int>(m_moduleIndexLevel) == m_depth;
  }
};

/**
 * Pre processing depth first iterator over the modules, the root with them. It does not read the
 * leaf nodes, which are most of a tree. A module has either modules or leaf nodes as children.
 */
template <typename NodePointerType>
class ModuleIterator : public NodeIteratorBase<NodePointerType> {
  using Base = NodeIteratorBase<NodePointerType>;
  using Base::m_current;
  using Base::m_root;

  unsigned int m_depth = 0;

public:
  using iterator_category = std::forward_iterator_tag;

  ModuleIterator() = default;

  ModuleIterator(NodePointerType root) : Base(root, root == nullptr || root->isLeaf() ? nullptr : root) {}

  unsigned int depth() const { return m_depth; }

  ModuleIterator& operator++()
  {
    if (!m_current->isLeafModule()) {
      m_current = m_current->firstChild();
      ++m_depth;
      return *this;
    }
    while (m_current != m_root && m_current->next() == nullptr) {
      m_current = m_current->parent();
      --m_depth;
    }
    m_current = m_current == m_root ? nullptr : m_current->next();
    return *this;
  }

  ModuleIterator operator++(int)
  {
    ModuleIterator copy(*this);
    ++(*this);
    return copy;
  }
};

/**
 * Post processing depth first iterator, with the root as the last node
 */
template <typename NodePointerType>
class PostDepthFirstIterator : public NodeIteratorBase<NodePointerType> {
  using Base = NodeIteratorBase<NodePointerType>;
  using Base::m_current;
  using Base::m_root;

  unsigned int m_depth = 0;

public:
  using iterator_category = std::forward_iterator_tag;

  PostDepthFirstIterator() = default;

  PostDepthFirstIterator(NodePointerType root) : Base(root, root)
  {
    if (root != nullptr)
      moveToFirstLeaf();
  }

  unsigned int depth() const { return m_depth; }

  PostDepthFirstIterator& operator++()
  {
    if (m_current == m_root) {
      m_current = nullptr;
    } else if (m_current->next() != nullptr) {
      m_current = m_current->next();
      moveToFirstLeaf();
    } else {
      m_current = m_current->parent();
      --m_depth;
    }
    return *this;
  }

  PostDepthFirstIterator operator++(int)
  {
    PostDepthFirstIterator copy(*this);
    ++(*this);
    return copy;
  }

private:
  void moveToFirstLeaf()
  {
    while (m_current->firstChild() != nullptr) {
      m_current = m_current->firstChild();
      ++m_depth;
    }
  }
};

/**
 * Leaf node iterator
 */
template <typename NodePointerType>
class LeafNodeIterator : public PostDepthFirstIterator<NodePointerType> {
  using Base = PostDepthFirstIterator<NodePointerType>;

public:
  LeafNodeIterator() = default;

  LeafNodeIterator(NodePointerType root) : Base(root) {}

  LeafNodeIterator& operator++()
  {
    do {
      Base::operator++();
    } while (!Base::isEnd() && Base::current()->firstChild() != nullptr);
    return *this;
  }

  LeafNodeIterator operator++(int)
  {
    LeafNodeIterator copy(*this);
    ++(*this);
    return copy;
  }
};

} // namespace infomap

#endif // TREE_ITERATORS_H_
