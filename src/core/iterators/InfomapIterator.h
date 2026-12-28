/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOMAP_ITERATOR_H_
#define INFOMAP_ITERATOR_H_

#include <cstddef>
#include <iterator>
#include <map>
#include <memory>
#include <vector>

namespace infomap {

class InfoNode;

/**
 * Pre processing depth first iterator, which knows the path to its node and the number of its module
 *
 * A default-constructed iterator is the end of any tree, so a standard algorithm takes
 * im.iterLeafNodes() and InfomapLeafIterator(). A loop can ask for isEnd() instead.
 *
 * Note:
 * This iterator presupposes that the next pointer of a node can't reach a node with a different parent.
 */
struct InfomapIterator {
protected:
  InfoNode* m_root = nullptr;
  InfoNode* m_current = nullptr;
  int m_moduleIndexLevel = -1; // The deepest level whose modules the module index counts, -1 for all
  unsigned int m_moduleIndex = 0;
  std::vector<unsigned int> m_path; // The tree path to current node (indexing starting from one!)
  unsigned int m_depth = 0;
  // Keeps storage that m_current may point into alive for as long as this position
  // exists. copy() returns the *base* class by value, so a derived iterator holding its own
  // nodes is sliced, and the m_current of the slice points into the storage of the temporary.
  // Anchoring it here means the slice keeps it. Empty for iterators that only point into the
  // engine's own tree.
  std::shared_ptr<void> m_positionStorage;

public:
#ifndef SWIG
  using iterator_category = std::forward_iterator_tag;
  using value_type = InfoNode;
  using difference_type = std::ptrdiff_t;
  using pointer = InfoNode*;
  using reference = InfoNode&;
#endif

  InfomapIterator() = default;

  InfomapIterator(InfoNode* nodePointer, int moduleIndexLevel = -1)
      : m_root(nodePointer), m_current(nodePointer), m_moduleIndexLevel(moduleIndexLevel) {}

  virtual ~InfomapIterator() = default;
  InfomapIterator(const InfomapIterator&) = default;
  InfomapIterator& operator=(const InfomapIterator&) = default;
  InfomapIterator(InfomapIterator&&) noexcept = default;
  InfomapIterator& operator=(InfomapIterator&&) noexcept = default;

  InfoNode* current() noexcept { return m_current; }

  const InfoNode* current() const noexcept { return m_current; }

  // As with a pointer, a const iterator can still change its node
  InfoNode& operator*() const noexcept { return *m_current; }

  InfoNode* operator->() const noexcept { return m_current; }

  bool operator==(const InfomapIterator& other) const noexcept { return m_current == other.m_current; }

  bool operator!=(const InfomapIterator& other) const noexcept { return m_current != other.m_current; }

  virtual InfomapIterator& operator++() noexcept;

  InfomapIterator operator++(int) noexcept
  {
    InfomapIterator copy(*this);
    ++(*this);
    return copy;
  }

  virtual InfomapIterator& stepForward() noexcept
  {
    ++(*this);
    return *this;
  }

  const std::vector<unsigned int>& path() const noexcept { return m_path; }

  unsigned int moduleIndex() const noexcept { return m_moduleIndex; }

  unsigned int moduleId() const noexcept { return m_moduleIndex + 1; }

  unsigned int childIndex() const noexcept { return m_path.empty() ? 0 : m_path.back() - 1; }

  unsigned int depth() const noexcept { return m_depth; }

  double modularCentrality() const noexcept;

  bool isEnd() const noexcept { return m_current == nullptr; }

  virtual InfomapIterator copy() const noexcept
  {
    return InfomapIterator(*this);
  }
};

struct InfomapModuleIterator : public InfomapIterator {
public:
  InfomapModuleIterator() = default;

  InfomapModuleIterator(InfoNode* nodePointer, int moduleIndexLevel = -1) : InfomapIterator(nodePointer, moduleIndexLevel) {}

  InfomapModuleIterator& operator++() noexcept override;

  InfomapModuleIterator operator++(int) noexcept
  {
    InfomapModuleIterator copy(*this);
    ++(*this);
    return copy;
  }

  InfomapIterator copy() const noexcept override
  {
    return InfomapModuleIterator(*this);
  }
};

struct InfomapLeafModuleIterator : public InfomapIterator {
public:
  InfomapLeafModuleIterator() = default;

  InfomapLeafModuleIterator(InfoNode* nodePointer, int moduleIndexLevel = -1)
      : InfomapIterator(nodePointer, moduleIndexLevel) { init(); }

  /**
   * Iterate to first leaf module
   */
  void init() noexcept;

  InfomapLeafModuleIterator& operator++() noexcept override;

  InfomapLeafModuleIterator operator++(int) noexcept
  {
    InfomapLeafModuleIterator copy(*this);
    ++(*this);
    return copy;
  }

  InfomapIterator copy() const noexcept override
  {
    return InfomapLeafModuleIterator(*this);
  }
};

struct InfomapLeafIterator : public InfomapIterator {
public:
  InfomapLeafIterator() = default;

  InfomapLeafIterator(InfoNode* nodePointer, int moduleIndexLevel = -1)
      : InfomapIterator(nodePointer, moduleIndexLevel) { init(); }

  /**
   * Iterate to first leaf node
   */
  void init() noexcept;

  InfomapLeafIterator& operator++() noexcept override;

  InfomapLeafIterator operator++(int) noexcept
  {
    InfomapLeafIterator copy(*this);
    ++(*this);
    return copy;
  }

  InfomapIterator copy() const noexcept override
  {
    return InfomapLeafIterator(*this);
  }
};

/**
 * Iterate over the whole tree, collecting physical nodes within same leaf modules
 * Note: The physical nodes are created when entering the parent module and removed
 * when leaving the module. The tree will not be modified.
 */
struct InfomapIteratorPhysical : public InfomapIterator {
#ifndef SWIG
  // Not a forward iterator: the physical nodes live no longer than the iterators that made them,
  // and two walks make nodes of their own
  using iterator_category = std::input_iterator_tag;
#endif

protected:
  using PhysNodes = std::map<unsigned int, InfoNode>;
  // Shared, so a copied or sliced position keeps the very nodes it points at and
  // not a deep copy: m_current and m_physIter would still point into the source's map.
  std::shared_ptr<PhysNodes> m_physNodes;
  PhysNodes::iterator m_physIter;
  InfomapIterator m_oldIter;

  //! Fresh storage for the next leaf module, leaving any handed-out position untouched.
  void resetPhysNodes()
  {
    m_physNodes = std::make_shared<PhysNodes>();
    anchorPhysNodes();
  }

  //! Point the base's anchor at this iterator's nodes. Called again after every
  //! assignment from a base iterator, which copies the base's empty anchor over ours.
  void anchorPhysNodes() { m_positionStorage = m_physNodes; }

public:
  InfomapIteratorPhysical() = default;

  InfomapIteratorPhysical(InfoNode* nodePointer, int moduleIndexLevel = -1)
      : InfomapIterator(nodePointer, moduleIndexLevel) {}

  ~InfomapIteratorPhysical() override = default;
  InfomapIteratorPhysical(const InfomapIteratorPhysical&) = default;
  InfomapIteratorPhysical(const InfomapIterator& other) : InfomapIterator(other) {}

  InfomapIteratorPhysical(InfomapIteratorPhysical&&) = default;
  // Also for a move, as operator++ goes back to an iterator that it has kept
  InfomapIteratorPhysical& operator=(const InfomapIteratorPhysical&) = default;

  InfomapIteratorPhysical& operator=(const InfomapIterator& other)
  {
    InfomapIterator::operator=(other);
    return *this;
  }

  InfomapIteratorPhysical& operator++() noexcept override;

  InfomapIteratorPhysical operator++(int) noexcept
  {
    InfomapIteratorPhysical copy(*this);
    ++(*this);
    return copy;
  }

  InfomapIterator copy() const noexcept override
  {
    return InfomapIteratorPhysical(*this);
  }
};

/**
 * Iterate over all physical leaf nodes, joining physical nodes within same leaf modules
 * Note: The physical nodes are created when entering the parent module and removed
 * when leaving the module. The tree will not be modified.
 */
struct InfomapLeafIteratorPhysical : public InfomapIteratorPhysical {
public:
  InfomapLeafIteratorPhysical() = default;

  InfomapLeafIteratorPhysical(InfoNode* nodePointer, int moduleIndexLevel = -1)
      : InfomapIteratorPhysical(nodePointer, moduleIndexLevel) { init(); }

  // No init() here: a copy has to stand where the source stands. init() advances past
  // non-leaves, so on a leaf position it is a no-op and on any other position it moves
  // the copy somewhere the source never was.
  InfomapLeafIteratorPhysical(const InfomapLeafIteratorPhysical& other) = default;

  ~InfomapLeafIteratorPhysical() override = default;
  InfomapLeafIteratorPhysical(InfomapLeafIteratorPhysical&&) = default;
  InfomapLeafIteratorPhysical& operator=(const InfomapLeafIteratorPhysical&) = default;

  /**
   * Iterate to first leaf node
   */
  void init() noexcept;

  InfomapLeafIteratorPhysical& operator++() noexcept override;

  InfomapLeafIteratorPhysical operator++(int) noexcept
  {
    InfomapLeafIteratorPhysical copy(*this);
    ++(*this);
    return copy;
  }

  InfomapIterator copy() const noexcept override
  {
    return InfomapLeafIteratorPhysical(*this);
  }
};

/**
 * Iterate parent by parent until it is nullptr
 */
struct InfomapParentIterator {
protected:
  InfoNode* m_current = nullptr;

public:
#ifndef SWIG
  using iterator_category = std::forward_iterator_tag;
  using value_type = InfoNode;
  using difference_type = std::ptrdiff_t;
  using pointer = InfoNode*;
  using reference = InfoNode&;
#endif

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

  InfomapParentIterator& stepForward() noexcept
  {
    ++(*this);
    return *this;
  }

  bool isEnd() const noexcept { return m_current == nullptr; }
};

} // namespace infomap

#endif // INFOMAP_ITERATOR_H_
