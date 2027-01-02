/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InfoNode.h"
#include <algorithm>
#include <cstddef>
#include <stdexcept>

namespace infomap {

ObjectiveExtras::ObjectiveExtras(const ObjectiveExtras& other)
    : metaData(other.metaData),
      layerTeleFlowData(other.layerTeleFlowData),
      teleportParts(other.teleportParts),
      metaCollection(other.metaCollection ? std::make_unique<MetaCollection>(*other.metaCollection) : nullptr)
{
}

void NodeDeleter::operator()(InfoNode* node) const noexcept
{
  if (node->isLeafOfTree())
    return;
  if (node->m_module && node->m_module->pool != nullptr)
    node->m_module->pool->free(node);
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
  linkIn(child.previous(), children.m_first, children.m_last, child.m_next);
  m_size += children.m_size - 1;
  children.release();
  return NodePtr(&child);
}

ChildList ChildList::putBack(NodePtr child, InfoNode* first, InfoNode* last, unsigned int numChildren) noexcept
{
  InfoNode* node = child.release();
  linkIn(node->previous(), node, node, node->m_next);
  m_size -= numChildren - 1;

  ChildList children;
  children.linkIn(nullptr, first, last, nullptr);
  children.m_size = numChildren;
  return children;
}

void ChildList::linkIn(InfoNode* previous, InfoNode* first, InfoNode* last, InfoNode* next) noexcept
{
  setPrevious(*first, previous);
  last->m_next = next;
  (previous != nullptr ? previous->m_next : m_first) = first;
  if (next != nullptr)
    setPrevious(*next, last);
  else
    m_last = last;
}

void ChildList::setPrevious(InfoNode& node, InfoNode* previous) noexcept
{
  if (node.m_module)
    node.m_module->previous = previous;
}

// -------------------------------- LiftedModule -------------------------------

LiftedModule::LiftedModule(NodePtr module, InfoNode* firstChild, InfoNode* lastChild, unsigned int numChildren) noexcept
    : m_module(std::move(module)), m_firstChild(firstChild), m_lastChild(lastChild), m_numChildren(numChildren) {}

void LiftedModule::restore() noexcept
{
  InfoNode& module = *m_module;
  module.children() = module.m_parent->children().putBack(std::move(m_module), m_firstChild, m_lastChild, m_numChildren);
  module.adoptChildren();
}

// --------------------------------- NodeEdges ---------------------------------

void NodeEdges::swap(NodeEdges& other) noexcept
{
  std::swap(m_block, other.m_block);
  const unsigned int outDegree = m_outDegree;
  const unsigned int inDegree = m_inDegree;
  const unsigned int ownsBlock = m_ownsBlock;
  m_outDegree = other.m_outDegree;
  m_inDegree = other.m_inDegree;
  m_ownsBlock = other.m_ownsBlock;
  other.m_outDegree = outDegree;
  other.m_inDegree = inDegree;
  other.m_ownsBlock = ownsBlock;
}

Range<InfoEdge*> NodeEdges::ownOut()
{
  if (!m_ownsBlock && m_outDegree > 0)
    throw std::logic_error("NodeEdges::ownOut(): the edges may be shared");
  return { m_block, m_block + m_outDegree };
}

Range<InfoEdge*> NodeEdges::ownIn()
{
  if (!m_ownsBlock && m_inDegree > 0)
    throw std::logic_error("NodeEdges::ownIn(): the edges may be shared");
  return { m_block + m_outDegree, m_block + m_outDegree + m_inDegree };
}

void NodeEdges::checkDegrees(unsigned int numOutEdges, unsigned int numInEdges)
{
  if (numOutEdges > maxDegree || numInEdges > maxDegree)
    throw std::length_error("A node has more links than there is room for");
}

InfoEdge* NodeEdges::useBlock(InfoEdge* block, unsigned int numOutEdges, unsigned int numInEdges)
{
  checkDegrees(numOutEdges, numInEdges);
  *this = {};
  m_block = block;
  m_outDegree = numOutEdges;
  m_inDegree = numInEdges;
  return block + numOutEdges + numInEdges;
}

void NodeEdges::make(unsigned int numOutEdges, unsigned int numInEdges)
{
  checkDegrees(numOutEdges, numInEdges);
  NodeEdges made;
  const std::size_t numEdges = static_cast<std::size_t>(numOutEdges) + numInEdges;
  if (numEdges > 0) {
    made.m_block = new InfoEdge[numEdges];
    made.m_ownsBlock = 1;
  }
  made.m_outDegree = numOutEdges;
  made.m_inDegree = numInEdges;
  swap(made);
}

void NodeEdges::addOut(const InfoEdge& edge)
{
  NodeEdges larger;
  larger.make(m_outDegree + 1, m_inDegree);
  *std::copy(out().begin(), out().end(), larger.ownOut().begin()) = edge;
  std::copy(in().begin(), in().end(), larger.ownIn().begin());
  swap(larger);
}

void NodeEdges::addIn(const InfoEdge& edge)
{
  NodeEdges larger;
  larger.make(m_outDegree, m_inDegree + 1);
  std::copy(out().begin(), out().end(), larger.ownOut().begin());
  *std::copy(in().begin(), in().end(), larger.ownIn().begin()) = edge;
  swap(larger);
}

// ---------------------------------- InfoNode ---------------------------------

NodePtr InfoNode::newModule(const FlowData& flow, NodePool* pool)
{
  auto part = std::make_unique<ModulePart>();
  part->teleport = flow;
  part->pool = pool;
  InfoNode* node = pool != nullptr ? pool->alloc(flow) : new InfoNode(flow);
  node->makeModule(std::move(part));
  return NodePtr(node);
}

void InfoNode::makeModule(std::unique_ptr<ModulePart> part) noexcept
{
  part->previous = previous();
  m_module = std::move(part);
}

void InfoNode::copyObjectiveData(const InfoNode& other)
{
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  objectiveData = other.objectiveData;
#endif
  ensurePhysicalNodes() = other.physicalNodes();
  // Allocated only if the other module has any
  if (moduleExtras() || !other.extras().empty())
    ensureExtras() = other.extras();
}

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
  node.number = number;
  node.m_edges.swap(m_edges);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  node.objectiveData = objectiveData;
#endif
  // This node keeps its place, for the list to put the new one there
  std::swap(node.m_module, m_module);
  m_module->previous = node.m_module->previous;
  node.adoptChildren();

  node.m_parent = m_parent;
  ChildList replacement;
  replacement.append(std::move(newNode));
  NodePtr self = m_parent->children().replace(*this, std::move(replacement));
  forgetPlace();
  return self;
}

unsigned int InfoNode::depth() const noexcept
{
  unsigned int depth = 0;
  const InfoNode* n = m_parent;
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
  if (m_parent != nullptr) {
    for (const InfoNode* sibling = m_parent->firstChild(); sibling != nullptr && sibling != this; sibling = sibling->m_next)
      ++childIndex;
  }
  return childIndex;
}

InfoNode* InfoNode::previous() const noexcept
{
  if (m_module)
    return m_module->previous;
  InfoNode* previous = nullptr;
  for (InfoNode* sibling = m_parent != nullptr ? m_parent->firstChild() : nullptr; sibling != nullptr; sibling = sibling->m_next) {
    if (sibling == this)
      return previous;
    previous = sibling;
  }
  return nullptr;
}

std::vector<unsigned int> InfoNode::calculatePath() const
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

InfoNode& InfoNode::addChild(NodePtr child)
{
  InfoNode& node = *child;
  ChildList& siblings = children();
  node.m_parent = this;
  siblings.append(std::move(child));
  return node;
}

std::vector<NodePtr> InfoNode::takeChildren()
{
  std::vector<NodePtr> nodes;
  nodes.reserve(childDegree());
  for (InfoNode& child : *this)
    nodes.emplace_back(&child);
  if (m_module)
    m_module->children.release();
  return nodes;
}

std::vector<NodePtr> InfoNode::takeFromParents(const std::vector<InfoNode*>& children)
{
  std::vector<NodePtr> nodes;
  nodes.reserve(children.size());
  for (InfoNode* child : children) {
    if (child->m_parent != nullptr)
      child->m_parent->children().release();
    nodes.emplace_back(child);
  }
  return nodes;
}

void InfoNode::forgetPlace() noexcept
{
  m_parent = nullptr;
  m_next = nullptr;
  if (m_module)
    m_module->previous = nullptr;
}

InfoNode& InfoNode::replaceChildrenWithOneNode()
{
  if (childDegree() == 1)
    return *firstChild();
  if (isLeaf())
    throw std::logic_error("replaceChildrenWithOneNode called on a node without any children.");
  if (firstChild()->isLeaf())
    throw std::logic_error("replaceChildrenWithOneNode called on a node without any grandchildren.");
  NodePtr newNode = newModule({}, m_module->pool);
  newNode->children() = std::move(children());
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
  for (InfoNode& child : *this)
    child.m_parent = m_parent;
  InfoNode* first = firstChild();
  InfoNode* last = lastChild();
  const unsigned int numChildren = childDegree();
  return { m_parent->children().replace(*this, std::move(children())), first, last, numChildren };
}

void InfoNode::prependChildrenOf(InfoNode& module)
{
  if (module.isLeaf())
    return;
  for (InfoNode& child : module)
    child.m_parent = this;
  children().prepend(std::move(module.children()));
}

void InfoNode::appendChildrenOf(InfoNode& module)
{
  if (module.isLeaf())
    return;
  for (InfoNode& child : module)
    child.m_parent = this;
  children().append(std::move(module.children()));
}

void InfoNode::renew(const FlowData& flowData) noexcept
{
  data = flowData;
  index = 0;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  objectiveData.clear();
#endif
  if (m_module) {
    m_module->teleport = flowData;
    m_module->codelength = 0.0;
    m_module->physicalNodes.clear();
    m_module->extras.reset();
  }
  m_edges = {};
}

void InfoNode::deleteChildren() noexcept
{
  if (m_module)
    m_module->children.clear();
  if (moduleExtras())
    moduleExtras()->collapsedChildren.clear();
}

void InfoNode::sortChildrenOnFlow(bool recurse)
{
  const auto hasMoreFlow = [](const InfoNode& a, const InfoNode& b) { return a.data.flow > b.data.flow; };
  if (!std::is_sorted(begin(), end(), hasMoreFlow)) {
    auto nodes = takeChildren();
    std::sort(nodes.begin(), nodes.end(), [&](const NodePtr& a, const NodePtr& b) { return hasMoreFlow(*a, *b); });
    for (NodePtr& node : nodes)
      addChild(std::move(node));
  }
  if (recurse) {
    for (InfoNode& child : *this)
      child.sortChildrenOnFlow(recurse);
  }
}

unsigned int InfoNode::collapseChildren()
{
  auto& collapsed = ensureModuleExtras().collapsedChildren;
  collapsed = std::move(children());
  return collapsed.size();
}

unsigned int InfoNode::expandChildren()
{
  if (collapsedFirstChild() == nullptr)
    return 0;
  if (!isLeaf())
    throw std::logic_error("Expand collapsed children called on a node that already has children.");
  children() = std::move(moduleExtras()->collapsedChildren);
  return childDegree();
}

} // namespace infomap
