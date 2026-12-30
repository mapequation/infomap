/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef TREE_ITERATORS_H_
#define TREE_ITERATORS_H_

#include <iterator>

namespace infomap {

/**
 * The types and the access to the current node that every iterator over the tree has.
 *
 * They are forward iterators, so the standard algorithms take them. A default-constructed one is
 * the end of any tree. The functions of InfoNode give them in pairs, as ranges.
 *
 * The iterators presuppose that the next pointer of a node can't reach a node with a different parent.
 */
template <typename NodePointerType> // pointer or const pointer
class NodeIteratorBase {
public:
  using value_type = typename std::iterator_traits<NodePointerType>::value_type;
  using difference_type = typename std::iterator_traits<NodePointerType>::difference_type;
  using reference = typename std::iterator_traits<NodePointerType>::reference;
  using pointer = typename std::iterator_traits<NodePointerType>::pointer;

  reference operator*() const { return *m_current; }

  pointer operator->() const { return m_current; }

  bool operator==(const NodeIteratorBase& rhs) const { return m_current == rhs.m_current; }

  bool operator!=(const NodeIteratorBase& rhs) const { return m_current != rhs.m_current; }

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
  using iterator_category = std::forward_iterator_tag;

  ChildIterator() = default;

  ChildIterator(NodePointerType parent) : Base(parent, parent == nullptr ? nullptr : parent->firstChild()) {}

  ChildIterator& operator++()
  {
    NodePointerType sibling = m_current->next();
    m_current = sibling != nullptr && sibling->parent() == m_root ? sibling : nullptr;
    return *this;
  }

  ChildIterator operator++(int)
  {
    ChildIterator copy(*this);
    ++(*this);
    return copy;
  }
};

/**
 * Iterator over the children of a module of modules
 */
template <typename NodePointerType>
class ChildModuleIterator : public NodeIteratorBase<NodePointerType> {
  using Base = NodeIteratorBase<NodePointerType>;
  using Base::m_current;
  using Base::m_root;

public:
  using iterator_category = std::forward_iterator_tag;

  ChildModuleIterator() = default;

  ChildModuleIterator(NodePointerType parent) : Base(parent, parent->isLeaf() ? nullptr : &parent->firstChild()->asModule()) {}

  ChildModuleIterator& operator++()
  {
    const auto sibling = m_current->next();
    m_current = sibling != nullptr && sibling->parent() == m_root ? &sibling->asModule() : nullptr;
    return *this;
  }

  ChildModuleIterator operator++(int)
  {
    ChildModuleIterator copy(*this);
    ++(*this);
    return copy;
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
      m_current = &m_current->firstChild()->asModule();
      ++m_depth;
      return *this;
    }
    while (m_current != m_root && m_current->next() == nullptr) {
      m_current = m_current->parent();
      --m_depth;
    }
    m_current = m_current == m_root ? nullptr : &m_current->next()->asModule();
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
  using Base::m_root;

  unsigned int m_depth = 0;

protected:
  using Base::m_current;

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
  using Base::m_current;

public:
  LeafNodeIterator() = default;

  LeafNodeIterator(NodePointerType root) : Base(root) {}

  LeafNodeIterator& operator++()
  {
    do {
      Base::operator++();
    } while (m_current != nullptr && !m_current->isLeaf());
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
