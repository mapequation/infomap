/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InfoNode.h"
#include "ObjectPool.h"
#include <algorithm>

namespace infomap {

unsigned int InfoNode::getMetaData(unsigned int dimension) noexcept
{
  const auto& md = metaData();
  if (dimension >= md.size())
    return 0;
  auto meta = md[dimension];
  return meta < 0 ? 0 : static_cast<unsigned int>(meta);
}

InfoNodeExtras::InfoNodeExtras(const InfoNodeExtras& other)
    : metaData(other.metaData),
      layerTeleFlowData(other.layerTeleFlowData),
      metaCollection(other.metaCollection ? std::make_unique<MetaCollection>(*other.metaCollection) : nullptr)
{
}

void InfoNode::destroyNode(InfoNode* node) noexcept
{
  if (node->m_pool != nullptr)
    node->m_pool->free(node);
  else
    delete node;
}

InfoNode::~InfoNode() noexcept
{
  releaseEdges();
  deleteChildren();

  if (m_next != nullptr)
    m_next->m_previous = m_previous;
  if (m_previous != nullptr)
    m_previous->m_next = m_next;
  if (m_parent != nullptr) {
    if (m_parent->m_firstChild == this)
      m_parent->m_firstChild = m_next;
    if (m_parent->m_lastChild == this)
      m_parent->m_lastChild = m_previous;
  }
}

void InfoNode::reserveEdges(unsigned int numOutEdges, unsigned int numInEdges)
{
  if (numOutEdges <= m_outCapacity && numInEdges <= m_inCapacity)
    return;
  numOutEdges = std::max(numOutEdges, m_outCapacity);
  numInEdges = std::max(numInEdges, m_inCapacity);
  auto* edges = new InfoEdge[static_cast<std::size_t>(numOutEdges) + numInEdges];
  std::copy(begin_outEdge(), end_outEdge(), edges);
  std::copy(begin_inEdge(), end_inEdge(), edges + numOutEdges);
  if (m_ownsEdges)
    delete[] m_edges;
  m_edges = edges;
  m_ownsEdges = true;
  m_outCapacity = numOutEdges;
  m_inCapacity = numInEdges;
}

void InfoNode::moveTo(InfoNode& node) noexcept
{
  node.data = data;
  node.index = index;
  node.dirty = dirty;
  node.dangling = dangling;
  std::swap(node.m_ownsEdges, m_ownsEdges);
  std::swap(node.m_edges, m_edges);
  std::swap(node.m_outCapacity, m_outCapacity);
  std::swap(node.m_inCapacity, m_inCapacity);
  std::swap(node.m_outDegree, m_outDegree);
  std::swap(node.m_inDegree, m_inDegree);
  node.stateId = stateId;
  node.physicalId = physicalId;
  node.layerId = layerId;
  node.m_owner = m_owner;
  node.codelength = codelength;
  node.physicalNodes = std::move(physicalNodes);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  node.lossyEntropy = lossyEntropy;
  node.lossyFlowLogFlow = lossyFlowLogFlow;
#endif
  node.m_numLeafMembers = m_numLeafMembers;
  node.m_extras = std::move(m_extras);

  std::swap(node.m_firstChild, m_firstChild);
  std::swap(node.m_lastChild, m_lastChild);
  std::swap(node.m_childDegree, m_childDegree);
  for (InfoNode* child = node.m_firstChild; child != nullptr; child = child->m_next)
    child->m_parent = &node;

  std::swap(node.m_parent, m_parent);
  std::swap(node.m_previous, m_previous);
  std::swap(node.m_next, m_next);
  if (node.m_previous != nullptr)
    node.m_previous->m_next = &node;
  else if (node.m_parent != nullptr)
    node.m_parent->m_firstChild = &node;
  if (node.m_next != nullptr)
    node.m_next->m_previous = &node;
  else if (node.m_parent != nullptr)
    node.m_parent->m_lastChild = &node;
}

unsigned int InfoNode::depth() const noexcept
{
  unsigned int depth = 0;
  InfoNode* n = m_parent;
  while (n != nullptr) {
    ++depth;
    n = n->m_parent;
  }
  return depth;
}

unsigned int InfoNode::firstDepthBelow() const noexcept
{
  unsigned int depthBelow = 0;
  InfoNode* child = m_firstChild;
  while (child != nullptr) {
    ++depthBelow;
    child = child->m_firstChild;
  }
  return depthBelow;
}

unsigned int InfoNode::childIndex() const noexcept
{
  unsigned int childIndex = 0;
  const InfoNode* n(this);
  while (n->m_previous) {
    n = n->m_previous;
    ++childIndex;
  }
  return childIndex;
}

std::vector<unsigned int> InfoNode::calculatePath() const noexcept
{
  const InfoNode* current = this;
  std::vector<unsigned int> path;
  while (current->m_parent != nullptr) {
    path.push_back(current->childIndex() + 1);
    current = current->m_parent;
    if (current->m_owner != nullptr) {
      current = current->m_owner;
    }
  }
  std::reverse(path.begin(), path.end());
  return path;
}

void InfoNode::addChild(InfoNode* child) noexcept
{
  if (m_firstChild == nullptr) {
    child->m_previous = nullptr;
    m_firstChild = child;
  } else {
    child->m_previous = m_lastChild;
    m_lastChild->m_next = child;
  }
  m_lastChild = child;
  child->m_next = nullptr;
  child->m_parent = this;
  ++m_childDegree;
}

void InfoNode::forgetPlace() noexcept
{
  m_parent = nullptr;
  m_previous = nullptr;
  m_next = nullptr;
}

void InfoNode::releaseChildren() noexcept
{
  m_firstChild = nullptr;
  m_lastChild = nullptr;
  m_childDegree = 0;
}

InfoNode& InfoNode::replaceChildrenWithOneNode()
{
  if (childDegree() == 1)
    return *m_firstChild;
  if (m_firstChild == nullptr)
    throw std::logic_error("replaceChildrenWithOneNode called on a node without any children.");
  if (m_firstChild->m_firstChild == nullptr)
    throw std::logic_error("replaceChildrenWithOneNode called on a node without any grandchildren.");
  auto* middleNode = m_pool != nullptr ? m_pool->alloc() : new InfoNode();
  middleNode->m_pool = m_pool;
  InfoNode::child_iterator nodeIt = begin_child();
  unsigned int numOriginalChildrenLeft = m_childDegree;
  auto d0 = m_childDegree;
  do {
    InfoNode* n = nodeIt.current();
    ++nodeIt;
    middleNode->addChild(n);
  } while (--numOriginalChildrenLeft != 0);

  releaseChildren();
  addChild(middleNode);
  auto d1 = middleNode->replaceChildrenWithGrandChildren();
  if (d1 != d0)
    throw std::logic_error("replaceChildrenWithOneNode replaced different number of children as having before");
  return *middleNode;
}

unsigned int InfoNode::replaceChildrenWithGrandChildren() noexcept
{
  if (m_firstChild == nullptr)
    return 0;
  InfoNode::child_iterator nodeIt = begin_child();
  unsigned int numOriginalChildrenLeft = m_childDegree;
  unsigned int numChildrenReplaced = 0;
  do {
    InfoNode* n = nodeIt.current();
    ++nodeIt;
    numChildrenReplaced += n->replaceWithChildren();
  } while (--numOriginalChildrenLeft != 0);
  return numChildrenReplaced;
}

unsigned int InfoNode::replaceWithChildren() noexcept
{
  if (isLeaf() || isRoot())
    return 0;

  // Re-parent children
  unsigned int deltaChildDegree = 0;
  InfoNode* child = m_firstChild;
  do {
    child->m_parent = m_parent;
    child = child->m_next;
    ++deltaChildDegree;
  } while (child != nullptr);
  m_parent->m_childDegree += deltaChildDegree - 1; // -1 as this node is deleted

  m_firstChild->m_previous = m_previous;
  m_lastChild->m_next = m_next;

  if (m_parent->m_firstChild == this) {
    m_parent->m_firstChild = m_firstChild;
  } else {
    m_previous->m_next = m_firstChild;
  }

  if (m_parent->m_lastChild == this) {
    m_parent->m_lastChild = m_lastChild;
  } else {
    m_next->m_previous = m_lastChild;
  }

  destroyLifted();
  return 1;
}

void InfoNode::removeModulesOf(const std::vector<InfoNode*>& leafNodes) noexcept
{
  for (InfoNode* leaf : leafNodes)
    leaf->m_parent = this;
  for (InfoNode* module = m_firstChild; module != nullptr;) {
    InfoNode* next = module->m_next;
    module->destroyLifted();
    module = next;
  }
  releaseChildren();
}

bool InfoNode::liftChildrenIntoParent() noexcept
{
  if (isLeaf() || isRoot())
    return false;

  unsigned int numChildren = 0;
  for (InfoNode* child = m_firstChild; child != nullptr; child = child->m_next) {
    child->m_parent = m_parent;
    ++numChildren;
  }
  m_parent->m_childDegree += numChildren - 1;

  m_firstChild->m_previous = m_previous;
  m_lastChild->m_next = m_next;
  if (m_previous != nullptr)
    m_previous->m_next = m_firstChild;
  else
    m_parent->m_firstChild = m_firstChild;
  if (m_next != nullptr)
    m_next->m_previous = m_lastChild;
  else
    m_parent->m_lastChild = m_lastChild;
  return true;
}

void InfoNode::restoreLiftedChildren() noexcept
{
  // The lifted chain runs from firstChild up to (excluding) this node's old next sibling.
  unsigned int numChildren = 0;
  for (InfoNode* child = m_firstChild; child != m_next; child = child->m_next) {
    child->m_parent = this;
    ++numChildren;
  }
  m_parent->m_childDegree -= numChildren - 1;

  if (m_previous != nullptr)
    m_previous->m_next = this;
  else
    m_parent->m_firstChild = this;
  if (m_next != nullptr)
    m_next->m_previous = this;
  else
    m_parent->m_lastChild = this;
  m_firstChild->m_previous = nullptr;
  m_lastChild->m_next = nullptr;
}

void InfoNode::destroyLifted() noexcept
{
  // The destructor would delete the children and link the siblings to each other
  releaseChildren();
  forgetPlace();
  destroyNode(this);
}

void InfoNode::prependChildrenOf(InfoNode& module) noexcept
{
  for (auto& child : module)
    child.m_parent = this;
  module.m_lastChild->m_next = m_firstChild;
  m_firstChild->m_previous = module.m_lastChild;
  m_firstChild = module.m_firstChild;
  m_childDegree += module.m_childDegree;
  module.releaseChildren();
}

void InfoNode::appendChildrenOf(InfoNode& module) noexcept
{
  for (auto& child : module)
    child.m_parent = this;
  m_lastChild->m_next = module.m_firstChild;
  module.m_firstChild->m_previous = m_lastChild;
  m_lastChild = module.m_lastChild;
  m_childDegree += module.m_childDegree;
  module.releaseChildren();
}

void InfoNode::renew(const FlowData& flowData) noexcept
{
  data = flowData;
  index = 0;
  stateId = 0;
  physicalId = 0;
  layerId = 0;
  codelength = 0.0;
  dirty = false;
  physicalNodes.clear();
  m_extras.reset();
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  lossyEntropy = 0.0;
  lossyFlowLogFlow = 0.0;
#endif
  m_numLeafMembers = 0;
  releaseEdges();
}

void InfoNode::remove(bool removeChildren) noexcept
{
  m_firstChild = removeChildren ? nullptr : m_firstChild;
  destroyNode(this);
}

void InfoNode::deleteChildren() noexcept
{
  auto delete_child_chain = [](InfoNode*& first, InfoNode*& last) {
    if (first == nullptr)
      return;

    InfoNode* node = first;
    while (node != nullptr) {
      InfoNode* next_node = node->m_next;
      destroyNode(node);
      node = next_node;
    }

    first = nullptr;
    last = nullptr;
  };

  delete_child_chain(m_firstChild, m_lastChild);
  if (m_extras)
    delete_child_chain(m_extras->collapsedFirstChild, m_extras->collapsedLastChild);
  m_childDegree = 0;
}

void InfoNode::calcChildDegree() noexcept
{
  if (m_firstChild == nullptr)
    m_childDegree = 0;
  else if (m_firstChild == m_lastChild)
    m_childDegree = 1;
  else {
    m_childDegree = 0;
    for (auto& child : children()) {
      (void)child;
      ++m_childDegree;
    }
  }
}

void InfoNode::initClean() noexcept
{
  releaseChildren();
  if (m_extras) {
    m_extras->collapsedFirstChild = nullptr;
    m_extras->collapsedLastChild = nullptr;
  }
  forgetPlace();
  physicalNodes.clear();
}

void InfoNode::sortChildrenOnFlow(bool recurse) noexcept
{
  if (childDegree() == 0)
    return;
  std::vector<InfoNode*> nodes(childDegree());
  double lastFlow = 1.0;
  bool isSorted = true;
  unsigned int i = 0;
  for (InfoNode& child : children()) {
    if (child.data.flow > lastFlow) {
      isSorted = false;
    }
    nodes[i] = &child;
    lastFlow = child.data.flow;
    ++i;
  }
  if (!isSorted) {
    std::sort(nodes.begin(), nodes.end(), [](const InfoNode* a, const InfoNode* b) {
      return b->data.flow < a->data.flow;
    });
    releaseChildren();
    for (auto node : nodes) {
      addChild(node);
    }
  }
  if (recurse) {
    for (InfoNode& child : children())
      child.sortChildrenOnFlow(recurse);
  }
}

unsigned int InfoNode::collapseChildren()
{
  auto& extras = ensureExtras();
  std::swap(extras.collapsedFirstChild, m_firstChild);
  std::swap(extras.collapsedLastChild, m_lastChild);
  unsigned int numCollapsedChildren = childDegree();
  releaseChildren();
  return numCollapsedChildren;
}

unsigned int InfoNode::expandChildren()
{
  bool haveCollapsedChildren = collapsedFirstChild() != nullptr;
  if (haveCollapsedChildren) {
    if (m_firstChild != nullptr || m_lastChild != nullptr)
      throw std::logic_error("Expand collapsed children called on a node that already has children.");
    std::swap(m_extras->collapsedFirstChild, m_firstChild);
    std::swap(m_extras->collapsedLastChild, m_lastChild);
    calcChildDegree();
    return childDegree();
  }
  return 0;
}

} // namespace infomap
