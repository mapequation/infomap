/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InfoNode.h"
#include <algorithm>
#include <stdexcept>

namespace infomap {

unsigned int InfoNode::getMetaData(unsigned int dimension) noexcept
{
  const auto& md = metaData();
  if (dimension >= md.size())
    return 0;
  auto meta = md[dimension];
  return meta < 0 ? 0 : static_cast<unsigned int>(meta);
}

ObjectiveExtras::ObjectiveExtras(const ObjectiveExtras& other)
    : metaData(other.metaData),
      layerTeleFlowData(other.layerTeleFlowData),
      metaCollection(other.metaCollection ? std::make_unique<MetaCollection>(*other.metaCollection) : nullptr)
{
}

void NodeDeleter::operator()(InfoNode* node) const noexcept
{
  if (node->m_isInLeafStore)
    return;
  if (!node->m_isModule) {
    delete node;
    return;
  }
  ModuleNode& module = node->self();
  if (module.m_pool != nullptr)
    module.m_pool->free(&module);
  else
    delete &module;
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

ModulePtr ChildList::replace(ModuleNode& child, ChildList&& children) noexcept
{
  linkIn(child.m_previous, children.m_first, children.m_last, child.m_next);
  m_size += children.m_size - 1;
  children.release();
  return ModulePtr(&child);
}

ChildList ChildList::putBack(ModulePtr child, InfoNode* first, InfoNode* last, unsigned int numChildren) noexcept
{
  ModuleNode* node = child.release();
  linkIn(node->m_previous, node, node, node->m_next);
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
  if (node.m_isModule)
    node.self().m_previous = previous;
}

// -------------------------------- LiftedModule -------------------------------

LiftedModule::LiftedModule(ModulePtr module, InfoNode* firstChild, InfoNode* lastChild, unsigned int numChildren) noexcept
    : m_module(std::move(module)), m_firstChild(firstChild), m_lastChild(lastChild), m_numChildren(numChildren) {}

void LiftedModule::restore() noexcept
{
  ModuleNode& module = *m_module;
  module.m_children = module.m_parent->m_children.putBack(std::move(m_module), m_firstChild, m_lastChild, m_numChildren);
  module.adoptChildren();
}

// --------------------------------- NodeEdges ---------------------------------

void NodeEdges::swap(NodeEdges& other) noexcept
{
  std::swap(m_block, other.m_block);
  std::swap(m_outDegree, other.m_outDegree);
  const unsigned int inDegree = m_inDegree;
  const unsigned int ownsBlock = m_ownsBlock;
  m_inDegree = other.m_inDegree;
  m_ownsBlock = other.m_ownsBlock;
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

InfoEdge* NodeEdges::useBlock(InfoEdge* block, unsigned int numOutEdges, unsigned int numInEdges) noexcept
{
  *this = {};
  m_block = block;
  m_outDegree = numOutEdges;
  m_inDegree = numInEdges;
  return block + numOutEdges + numInEdges;
}

void NodeEdges::make(unsigned int numOutEdges, unsigned int numInEdges)
{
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
  if (m_isModule)
    return self().m_previous;
  InfoNode* previous = nullptr;
  for (InfoNode* sibling = m_parent != nullptr ? m_parent->firstChild() : nullptr; sibling != nullptr; sibling = sibling->m_next) {
    if (sibling == this)
      return previous;
    previous = sibling;
  }
  return nullptr;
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
  m_next = nullptr;
  if (m_isModule)
    self().m_previous = nullptr;
}

// --------------------------------- ModuleNode --------------------------------

void ModuleNode::copyObjectiveData(const ModuleNode& other)
{
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  objectiveData = other.objectiveData;
#endif
  m_physicalNodes = other.m_physicalNodes;
  // Allocated only if the other module has any
  ObjectiveExtras copied = other.m_extras ? *other.m_extras : ObjectiveExtras();
  if (m_extras || !copied.empty())
    static_cast<ObjectiveExtras&>(ensureExtras()) = std::move(copied);
}

void ModuleNode::adoptChildren() noexcept
{
  // Not with the iterators, which stop at a node with another parent
  for (InfoNode* child = m_children.first(); child != nullptr; child = child->m_next)
    child->m_parent = this;
}

ModulePtr ModuleNode::moveTo(ModulePtr newModule) noexcept
{
  ModuleNode& module = *newModule;
  module.data = data;
  module.index = index;
  module.number = number;
  module.dangling = dangling;
  module.m_edges = std::move(m_edges);
  module.stateId = stateId;
  module.physicalId = physicalId;
  module.layerId = layerId;
  module.m_extras = std::move(m_extras);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  module.objectiveData = objectiveData;
#endif
  module.codelength = codelength;
  module.m_physicalNodes = std::move(m_physicalNodes);
  module.m_children = std::move(m_children);
  module.adoptChildren();

  module.m_parent = m_parent;
  ChildList replacement;
  replacement.append(std::move(newModule));
  ModulePtr old = m_parent->m_children.replace(*this, std::move(replacement));
  forgetPlace();
  return old;
}

InfoNode& ModuleNode::addChild(NodePtr child) noexcept
{
  InfoNode& node = *child;
  node.m_parent = this;
  m_children.append(std::move(child));
  return node;
}

ModuleNode& ModuleNode::addChild(ModulePtr child) noexcept
{
  return addChild(NodePtr(std::move(child))).self();
}

std::vector<NodePtr> ModuleNode::takeChildren()
{
  std::vector<NodePtr> nodes;
  nodes.reserve(childDegree());
  for (InfoNode& child : *this)
    nodes.emplace_back(&child);
  m_children.release();
  return nodes;
}

ModuleNode& ModuleNode::replaceChildrenWithOneNode()
{
  if (childDegree() == 1)
    return firstChild()->asModule();
  if (isLeaf())
    throw std::logic_error("replaceChildrenWithOneNode called on a node without any children.");
  if (firstChild()->isLeaf())
    throw std::logic_error("replaceChildrenWithOneNode called on a node without any grandchildren.");
  ModulePtr newModule(m_pool != nullptr ? m_pool->alloc() : new ModuleNode());
  newModule->m_pool = m_pool;
  newModule->m_children = std::move(m_children);
  newModule->adoptChildren();
  ModuleNode& middle = addChild(std::move(newModule));
  const unsigned int numChildren = middle.childDegree();
  if (middle.replaceChildrenWithGrandChildren() != numChildren)
    throw std::logic_error("replaceChildrenWithOneNode replaced different number of children as having before");
  return middle;
}

unsigned int ModuleNode::replaceChildrenWithGrandChildren() noexcept
{
  unsigned int numChildrenReplaced = 0;
  const InfoNode* lastOriginal = lastChild();
  for (InfoNode* child = firstChild(); child != nullptr;) {
    const bool isLast = child == lastOriginal;
    InfoNode* next = child->m_next;
    if (!child->isLeaf())
      numChildrenReplaced += child->self().replaceWithChildren();
    child = isLast ? nullptr : next;
  }
  return numChildrenReplaced;
}

unsigned int ModuleNode::replaceWithChildren() noexcept
{
  if (isLeaf() || isRoot())
    return 0;
  liftChildrenIntoParent(); // and drop the module
  return 1;
}

void ModuleNode::removeModulesOf(const std::vector<InfoNode*>& leafNodes)
{
  auto nodes = takeFromParents(leafNodes);
  deleteChildren();
  for (NodePtr& node : nodes)
    addChild(std::move(node));
}

LiftedModule ModuleNode::liftChildrenIntoParent() noexcept
{
  for (InfoNode& child : *this)
    child.m_parent = m_parent;
  InfoNode* first = firstChild();
  InfoNode* last = lastChild();
  const unsigned int numChildren = childDegree();
  return { m_parent->m_children.replace(*this, std::move(m_children)), first, last, numChildren };
}

void ModuleNode::prependChildrenOf(ModuleNode& module) noexcept
{
  if (module.isLeaf())
    return;
  for (InfoNode& child : module)
    child.m_parent = this;
  m_children.prepend(std::move(module.m_children));
}

void ModuleNode::appendChildrenOf(ModuleNode& module) noexcept
{
  if (module.isLeaf())
    return;
  for (InfoNode& child : module)
    child.m_parent = this;
  m_children.append(std::move(module.m_children));
}

void ModuleNode::renew(const FlowData& flowData) noexcept
{
  data = flowData;
  index = 0;
  stateId = 0;
  physicalId = 0;
  layerId = 0;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  objectiveData.clear();
#endif
  codelength = 0.0;
  m_physicalNodes.clear();
  m_extras.reset();
  m_edges = {};
}

void ModuleNode::deleteChildren() noexcept
{
  m_children.clear();
  if (m_extras)
    m_extras->collapsedChildren.clear();
}

void ModuleNode::sortChildrenOnFlow(bool recurse) noexcept
{
  const auto hasMoreFlow = [](const InfoNode& a, const InfoNode& b) { return a.data.flow > b.data.flow; };
  if (!std::is_sorted(begin(), end(), hasMoreFlow)) {
    auto nodes = takeChildren();
    std::sort(nodes.begin(), nodes.end(), [&](const NodePtr& a, const NodePtr& b) { return hasMoreFlow(*a, *b); });
    for (NodePtr& node : nodes)
      addChild(std::move(node));
  }
  if (recurse) {
    for (InfoNode& child : *this) {
      if (!child.isLeaf())
        child.self().sortChildrenOnFlow(recurse);
    }
  }
}

unsigned int ModuleNode::collapseChildren()
{
  auto& collapsed = ensureExtras().collapsedChildren;
  collapsed = std::move(m_children);
  return collapsed.size();
}

unsigned int ModuleNode::expandChildren()
{
  if (collapsedFirstChild() == nullptr)
    return 0;
  if (!isLeaf())
    throw std::logic_error("Expand collapsed children called on a node that already has children.");
  m_children = std::move(m_extras->collapsedChildren);
  return childDegree();
}

} // namespace infomap
