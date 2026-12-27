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

void NodeDeleter::operator()(InfoNode* node) const noexcept
{
  if (node->m_pool != nullptr)
    node->m_pool->free(node);
  else
    delete node;
}

// --------------------------------- ChildList ---------------------------------

void ChildList::clear() noexcept
{
  InfoNode* child = m_first;
  release();
  while (child != nullptr) {
    const NodePtr owned(child);
    child = child->m_next;
  }
}

void ChildList::append(NodePtr child) noexcept
{
  InfoNode* node = child.release();
  linkIn(m_last, node, node, nullptr);
  ++m_size;
}

void ChildList::append(ChildList&& other) noexcept
{
  if (other.empty())
    return;
  linkIn(m_last, other.m_first, other.m_last, nullptr);
  m_size += other.m_size;
  other.release();
}

void ChildList::prepend(ChildList&& other) noexcept
{
  if (other.empty())
    return;
  linkIn(nullptr, other.m_first, other.m_last, m_first);
  m_size += other.m_size;
  other.release();
}

NodePtr ChildList::replace(InfoNode& child, ChildList&& children) noexcept
{
  linkIn(child.m_previous, children.m_first, children.m_last, child.m_next);
  m_size += children.m_size - 1;
  children.release();
  return NodePtr(&child);
}

ChildList ChildList::putBack(NodePtr child, InfoNode* first, InfoNode* last, unsigned int numChildren) noexcept
{
  InfoNode* node = child.release();
  linkIn(node->m_previous, node, node, node->m_next);
  m_size -= numChildren - 1;

  ChildList children;
  children.linkIn(nullptr, first, last, nullptr);
  children.m_size = numChildren;
  return children;
}

NodePtr ChildList::take(InfoNode& child) noexcept
{
  (child.m_previous != nullptr ? child.m_previous->m_next : m_first) = child.m_next;
  (child.m_next != nullptr ? child.m_next->m_previous : m_last) = child.m_previous;
  --m_size;
  child.forgetPlace();
  return NodePtr(&child);
}

void ChildList::linkIn(InfoNode* previous, InfoNode* first, InfoNode* last, InfoNode* next) noexcept
{
  first->m_previous = previous;
  last->m_next = next;
  (previous != nullptr ? previous->m_next : m_first) = first;
  (next != nullptr ? next->m_previous : m_last) = last;
}

// -------------------------------- LiftedModule -------------------------------

LiftedModule::LiftedModule(NodePtr module, InfoNode* firstChild, InfoNode* lastChild, unsigned int numChildren) noexcept
    : m_module(std::move(module)), m_firstChild(firstChild), m_lastChild(lastChild), m_numChildren(numChildren) {}

void LiftedModule::restore() noexcept
{
  InfoNode& module = *m_module;
  module.m_children = module.m_parent->m_children.putBack(std::move(m_module), m_firstChild, m_lastChild, m_numChildren);
  module.adoptChildren();
}

// --------------------------------- NodeEdges ---------------------------------

void NodeEdges::swap(NodeEdges& other) noexcept
{
  std::swap(m_block, other.m_block);
  std::swap(m_outCapacity, other.m_outCapacity);
  std::swap(m_outDegree, other.m_outDegree);
  std::swap(m_inDegree, other.m_inDegree);
  const unsigned int inCapacity = m_inCapacity;
  const unsigned int ownsBlock = m_ownsBlock;
  m_inCapacity = other.m_inCapacity;
  m_ownsBlock = other.m_ownsBlock;
  other.m_inCapacity = inCapacity;
  other.m_ownsBlock = ownsBlock;
}

void NodeEdges::reserve(unsigned int numOutEdges, unsigned int numInEdges)
{
  if (numOutEdges <= m_outCapacity && numInEdges <= m_inCapacity)
    return;
  NodeEdges larger;
  larger.m_outCapacity = std::max(numOutEdges, m_outCapacity);
  larger.m_inCapacity = std::max<unsigned int>(numInEdges, m_inCapacity);
  larger.m_block = new InfoEdge[static_cast<std::size_t>(larger.m_outCapacity) + larger.m_inCapacity];
  larger.m_ownsBlock = 1;
  std::copy(beginOut(), endOut(), larger.beginOut());
  std::copy(beginIn(), endIn(), larger.beginIn());
  larger.m_outDegree = m_outDegree;
  larger.m_inDegree = m_inDegree;
  swap(larger);
}

InfoEdge* NodeEdges::useBlock(InfoEdge* block, unsigned int numOutEdges, unsigned int numInEdges) noexcept
{
  m_block = block;
  m_outCapacity = numOutEdges;
  m_inCapacity = numInEdges;
  return block + numOutEdges + numInEdges;
}

// ---------------------------------- InfoNode ---------------------------------

void InfoNode::reserveEdges(unsigned int numOutEdges, unsigned int numInEdges) { m_edges.reserve(numOutEdges, numInEdges); }

void InfoNode::adoptChildren() noexcept
{
  // Not with the iterators, which stop at a node with another parent
  for (InfoNode* child = firstChild(); child != nullptr; child = child->m_next)
    child->m_parent = this;
}

NodePtr InfoNode::moveTo(NodePtr newNode) noexcept
{
  InfoNode& node = *newNode;
  node.data = data;
  node.index = index;
  node.dirty = dirty;
  node.dangling = dangling;
  node.m_edges = std::move(m_edges);
  node.stateId = stateId;
  node.physicalId = physicalId;
  node.layerId = layerId;
  node.codelength = codelength;
  node.physicalNodes = std::move(physicalNodes);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  node.lossyEntropy = lossyEntropy;
  node.lossyFlowLogFlow = lossyFlowLogFlow;
#endif
  node.m_numLeafMembers = m_numLeafMembers;
  node.m_extras = std::move(m_extras);
  node.m_children = std::move(m_children);
  node.adoptChildren();

  node.m_parent = m_parent;
  ChildList replacement;
  replacement.append(std::move(newNode));
  NodePtr self = m_parent->m_children.replace(*this, std::move(replacement));
  forgetPlace();
  return self;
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
  const InfoNode* child = firstChild();
  while (child != nullptr) {
    ++depthBelow;
    child = child->firstChild();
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
    if (current->owner() != nullptr)
      current = current->owner();
  }
  std::reverse(path.begin(), path.end());
  return path;
}

InfoNode& InfoNode::addChild(NodePtr child) noexcept
{
  InfoNode& node = *child;
  node.m_parent = this;
  m_children.append(std::move(child));
  return node;
}

void InfoNode::addChild(InfoNode* child) noexcept { addChild(NodePtr(child)); }

std::vector<NodePtr> InfoNode::takeChildren()
{
  std::vector<NodePtr> nodes;
  nodes.reserve(childDegree());
  for (InfoNode& child : children())
    nodes.emplace_back(&child);
  m_children.release();
  return nodes;
}

std::vector<NodePtr> InfoNode::takeFromParents(const std::vector<InfoNode*>& children)
{
  std::vector<NodePtr> nodes;
  nodes.reserve(children.size());
  for (InfoNode* child : children) {
    if (child->m_parent != nullptr)
      child->m_parent->m_children.release();
    nodes.emplace_back(child);
  }
  return nodes;
}

void InfoNode::forgetPlace() noexcept
{
  m_parent = nullptr;
  m_previous = nullptr;
  m_next = nullptr;
}

InfoNode& InfoNode::replaceChildrenWithOneNode()
{
  if (childDegree() == 1)
    return *firstChild();
  if (isLeaf())
    throw std::logic_error("replaceChildrenWithOneNode called on a node without any children.");
  if (firstChild()->isLeaf())
    throw std::logic_error("replaceChildrenWithOneNode called on a node without any grandchildren.");
  NodePtr newNode(m_pool != nullptr ? m_pool->alloc() : new InfoNode());
  newNode->m_pool = m_pool;
  newNode->m_children = std::move(m_children);
  newNode->adoptChildren();
  InfoNode& middleNode = addChild(std::move(newNode));
  const unsigned int numChildren = middleNode.childDegree();
  if (middleNode.replaceChildrenWithGrandChildren() != numChildren)
    throw std::logic_error("replaceChildrenWithOneNode replaced different number of children as having before");
  return middleNode;
}

unsigned int InfoNode::replaceChildrenWithGrandChildren() noexcept
{
  unsigned int numChildrenReplaced = 0;
  const InfoNode* lastOriginal = lastChild();
  for (InfoNode* child = firstChild(); child != nullptr;) {
    const bool isLast = child == lastOriginal;
    InfoNode* next = child->m_next;
    numChildrenReplaced += child->replaceWithChildren();
    child = isLast ? nullptr : next;
  }
  return numChildrenReplaced;
}

unsigned int InfoNode::replaceWithChildren() noexcept
{
  if (isLeaf() || isRoot())
    return 0;
  liftChildrenIntoParent(); // and drop the module
  return 1;
}

void InfoNode::removeModulesOf(const std::vector<InfoNode*>& leafNodes)
{
  auto nodes = takeFromParents(leafNodes);
  deleteChildren();
  for (NodePtr& node : nodes)
    addChild(std::move(node));
}

LiftedModule InfoNode::liftChildrenIntoParent() noexcept
{
  for (InfoNode& child : children())
    child.m_parent = m_parent;
  InfoNode* first = firstChild();
  InfoNode* last = lastChild();
  const unsigned int numChildren = childDegree();
  return { m_parent->m_children.replace(*this, std::move(m_children)), first, last, numChildren };
}

void InfoNode::prependChildrenOf(InfoNode& module) noexcept
{
  for (InfoNode& child : module)
    child.m_parent = this;
  m_children.prepend(std::move(module.m_children));
}

void InfoNode::appendChildrenOf(InfoNode& module) noexcept
{
  for (InfoNode& child : module)
    child.m_parent = this;
  m_children.append(std::move(module.m_children));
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
  m_edges = {};
}

void InfoNode::remove(bool removeChildren) noexcept
{
  if (removeChildren)
    m_children.release();
  const NodePtr self = m_parent != nullptr ? m_parent->m_children.take(*this) : NodePtr(this);
}

void InfoNode::deleteChildren() noexcept
{
  m_children.clear();
  if (m_extras)
    m_extras->collapsedChildren.clear();
}

void InfoNode::initClean() noexcept
{
  m_children.release();
  forgetPlace();
  physicalNodes.clear();
}

void InfoNode::sortChildrenOnFlow(bool recurse) noexcept
{
  const auto hasMoreFlow = [](const InfoNode& a, const InfoNode& b) { return a.data.flow > b.data.flow; };
  bool isSorted = true;
  for (const InfoNode& child : children())
    isSorted = isSorted && (child.m_previous == nullptr || !hasMoreFlow(child, *child.m_previous));
  if (!isSorted) {
    auto nodes = takeChildren();
    std::sort(nodes.begin(), nodes.end(), [&](const NodePtr& a, const NodePtr& b) { return hasMoreFlow(*a, *b); });
    for (NodePtr& node : nodes)
      addChild(std::move(node));
  }
  if (recurse) {
    for (InfoNode& child : children())
      child.sortChildrenOnFlow(recurse);
  }
}

unsigned int InfoNode::collapseChildren()
{
  auto& collapsed = ensureExtras().collapsedChildren;
  collapsed = std::move(m_children);
  return collapsed.size();
}

unsigned int InfoNode::expandChildren()
{
  if (collapsedFirstChild() == nullptr)
    return 0;
  if (!isLeaf())
    throw std::logic_error("Expand collapsed children called on a node that already has children.");
  m_children = std::move(m_extras->collapsedChildren);
  return childDegree();
}

} // namespace infomap
