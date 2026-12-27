/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InfomapBase.h"
#include "InfomapConfig.h"
#include "InfoNode.h"
#include "FlowData.h"
#include "BiasedMapEquation.h"
#include "MemMapEquation.h"
#include "MetaMapEquation.h"
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
#include "RegularizedMultilayerMapEquation.h"
#endif
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
#include "LossyMapEquation.h"
#endif
#include "InfomapOptimizer.h"
#include "../io/InfomapError.h"
#include "../io/RunMetadata.h"
#include "../io/OutputPlan.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/FaultInjection.h"
#include "../utils/format.h"
#include "../utils/formatters.h"

#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <iomanip>
#include <limits>
#include <map>
#include <queue>
#include <unordered_map>
#include <algorithm>
#include <array>
#include <numeric>
#include <cmath>
#include <cstring>
#include <exception>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

namespace {
  // The position of each child of a module, by address: an open-addressing hash table that
  // is at most half full.
  class NodeIndexTable {
  public:
    // An enumerator, as an odr-used static constexpr member needs a definition in C++14
    enum : unsigned int { notFound = std::numeric_limits<unsigned int>::max() };

    explicit NodeIndexTable(const InfoNode& parent)
    {
      std::size_t capacity = 4;
      while (capacity < 2 * static_cast<std::size_t>(parent.childDegree())) {
        capacity *= 2;
        --m_shift;
      }
      m_slots.resize(capacity, { nullptr, 0 });
      unsigned int index = 0;
      for (const InfoNode& node : parent) {
        std::size_t slot = firstSlot(&node);
        while (m_slots[slot].node != nullptr)
          slot = (slot + 1) & (m_slots.size() - 1);
        m_slots[slot] = { &node, index++ };
      }
    }

    unsigned int find(const InfoNode* node) const
    {
      for (std::size_t slot = firstSlot(node);; slot = (slot + 1) & (m_slots.size() - 1)) {
        if (m_slots[slot].node == node)
          return m_slots[slot].index;
        if (m_slots[slot].node == nullptr)
          return notFound;
      }
    }

  private:
    struct Slot {
      const InfoNode* node;
      unsigned int index;
    };

    // The top bits of a multiplicative hash; capacity 4 takes the top 2.
    std::size_t firstSlot(const InfoNode* node) const
    {
      return static_cast<std::size_t>((static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(node)) * 0x9E3779B97F4A7C15ull) >> m_shift);
    }

    unsigned int m_shift = 62;
    std::vector<Slot> m_slots;
  };

  // The index of each child of the modules, module by module. The children of a module are
  // a linked list through memory, so the processor waits for one before it can ask for the
  // next. Following the lists of several modules in turn has it wait for them together.
  void listChildIndices(const std::vector<InfoNode*>& modules, std::vector<unsigned int>& indices)
  {
    struct Lane {
      const InfoNode* node;
      unsigned int place;
    };
    constexpr unsigned int maxLanes = 16;
    std::array<Lane, maxLanes> lanes;
    unsigned int numLanes = 0;
    unsigned int nextPlace = 0;
    auto nextModule = modules.cbegin();
    const auto startModule = [&](Lane& lane) {
      while (nextModule != modules.cend()) {
        const InfoNode& module = **nextModule++;
        lane = { module.firstChild, nextPlace };
        nextPlace += module.childDegree();
        if (lane.node != nullptr) {
          lane.node->prefetchAll();
          return true;
        }
      }
      return false;
    };
    while (numLanes < maxLanes && startModule(lanes[numLanes]))
      ++numLanes;
    while (numLanes > 0) {
      for (unsigned int i = 0; i < numLanes;) {
        Lane& lane = lanes[i];
        indices[lane.place++] = lane.node->index;
        lane.node = lane.node->next;
        if (lane.node != nullptr)
          lane.node->prefetchAll();
        else if (!startModule(lane)) {
          lane = lanes[--numLanes];
          continue;
        }
        ++i;
      }
    }
  }

  // Above this many nodes, the first ones asked for can be gone from the cache when they are read
  constexpr unsigned int maxNodesToPrefetch = 4096;

  // Depth-prior bias (bits) for a hierarchy-stage accept test: the log-odds of a
  // Bernoulli depth prior, added to the codelength comparison. > 0 below the target
  // depth (toward deeper), < 0 above. Disabled for target 0 or strength <= 0 (a
  // negative would invert it; the public Config field is binding-settable).
  // Derivation: issue #308.
  double prefLevelsBias(unsigned int target, double strength, unsigned int currentDepth)
  {
    if (target == 0 || strength <= 0.0)
      return 0.0;
    constexpr double ln2 = 0.6931471805599453;
    const double delta = static_cast<double>(static_cast<int>(target) - static_cast<int>(currentDepth));
    return strength * (delta + 0.5) / ln2;
  }

  std::string compressionSummary(const std::vector<std::string>& compression)
  {
    if (compression.empty())
      return "0%";

    return io::stringify(compression, ", ");
  }

  // A sub-Infomap runs with the log muted, and one main run can start one per module.
  // Rendering text for its muted lines costs more than searching a small module, so the
  // callers below only build text that a visible line will show.
  bool isLogVisible() { return Log::isVisible(0, std::numeric_limits<int>::max()); }

  std::string logText(double value) { return isLogVisible() ? io::toPrecision(value) : std::string(); }

  std::string logPercent(double value) { return isLogVisible() ? Console::percent(value) : std::string(); }

  // Copy the objective-specific module aggregates from a sub-Infomap module onto the
  // main-tree module node made from it. calcCodelength and the deeper recursion read
  // these on module nodes (e.g. MemMapEquation reads parent.physicalNodes); without
  // them, higher-order and feature builds price the module wrongly.
  void copyModuleAggregates(InfoNode& module, const InfoNode& subModule)
  {
    module.physicalNodes = subModule.physicalNodes;
#ifndef SWIG
    // These feature-only fields live out-of-line in InfoNodeExtras to keep InfoNode
    // small; allocate extras only when the source actually carries them.
    if (!subModule.layerTeleFlowData().empty())
      module.ensureExtras().layerTeleFlowData = subModule.layerTeleFlowData();
    if (subModule.hasMetaCollection())
      module.ensureMetaCollection() = subModule.metaCollection();
#endif
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    module.lossyEntropy = subModule.lossyEntropy;
    module.lossyFlowLogFlow = subModule.lossyFlowLogFlow;
#endif
  }

} // namespace

std::map<unsigned int, std::vector<unsigned int>> InfomapBase::getMultilevelModules(bool states)
{
  if (haveMemory() && !states) {
    throw std::runtime_error("Cannot get multilevel modules on higher-order network without states.");
  }
  unsigned int maxDepth = maxTreeDepth();
  unsigned int numModuleLevels = maxDepth - 1;
  std::map<unsigned int, std::vector<unsigned int>> modules;
  if (maxDepth < 2) return modules;
  for (unsigned int level = 1; level <= numModuleLevels; ++level) {
    for (auto it(iterLeafNodes(static_cast<int>(level))); !it.isEnd(); ++it) {
      auto& node = *it;
      auto nodeId = states ? node.stateId : node.physicalId;
      modules[nodeId].push_back(it.moduleId());
    }
  }
  return modules;
}

// ===================================================
// IO
// ===================================================

std::string InfomapBase::codelengthText() const
{
  return isLogVisible() ? io::stringify(*this) : std::string();
}

std::ostream& operator<<(std::ostream& out, const InfomapBase& infomap)
{
  return infomap.toString(out);
}

// ===================================================
// Getters
// ===================================================

unsigned int InfomapBase::numLevels() const
{
  return maxTreeDepth();
}

unsigned int InfomapBase::depthOfFirstLeaf() const
{
  unsigned int depth = 0;
  InfoNode* n = m_root.firstChild;
  while (n != nullptr) {
    ++depth;
    n = n->firstChild;
  }
  return depth;
}

unsigned int InfomapBase::maxTreeDepth() const
{
  unsigned int maxDepth = 0;
  for (auto it = root().begin_tree(); !it.isEnd(); ++it) {
    const InfoNode& node = *it;
    if (node.isLeaf()) {
      if (it.depth() > maxDepth) {
        maxDepth = it.depth();
      }
    }
  }
  return maxDepth;
}

// ===================================================
// Run: Init: *
// ===================================================

InfomapBase& InfomapBase::initMetaData(const std::string& metaDataFile)
{
  m_network.readMetaData(metaDataFile);
  return *this;
}

InfomapBase& InfomapBase::initNetwork(Network& network)
{
  if (network.numNodes() == 0)
    throw std::domain_error("No nodes in network");
  // A fresh network init invalidates any previous hard partition restore buffer.
  m_originalLeafNodes.clear();
  if (m_root.firstChild != nullptr || m_root.collapsedFirstChild() != nullptr) {
    m_root.deleteChildren();
    m_leafNodes.clear();
  }
  generateSubNetwork(network);

  initOptimizer();

  // Per-instance network properties for entropy bias correction must be set after the
  // optimizer/objective exists and before init() reads them via calcCodelength().
  if (entropyBiasCorrection)
    m_optimizer->setNetworkProperties(network);

  init();
  return *this;
}

InfomapBase& InfomapBase::initNetwork(InfoNode& parent, bool asSuperNetwork, bool onlyLinkedNodes)
{
  m_originalLeafNodes.clear();
  generateSubNetwork(parent, onlyLinkedNodes);

  if (asSuperNetwork)
    transformNodeFlowToEnterFlow(m_root);

  // Before init() prices the one-level codelength with it (#1283).
  m_optimizer->setNumNetworkNodes(numLeafNodes());

  init();
  return *this;
}

void InfomapBase::generateSubNetwork(Network& network)
{
  unsigned int numNodes = network.numNodes();
  auto& metaData = network.metaData();
  numMetaDataDimensions = network.numMetaDataColumns();

  Console::detail(1, "build internal network with {} nodes and {} links", numNodes, network.numLinks());
  if (!metaData.empty()) {
    Console::detail(1, "with {} meta-data records in {} dimensions", metaData.size(), numMetaDataDimensions);
  }

  // With the links in factored form, the leaf nodes get their edges from it when asked
  // instead of storing one for every link it stands for. What rescales single edges or
  // reads the stored ones from several threads keeps the stored edges.
  m_virtualLeafEdges = nullptr;
  m_ownVirtualLeafEdges.reset();
  bool useVirtualLeafEdges = network.haveImplicitLinks() && !variableMarkovTime && !innerParallelization && VirtualLeafEdges::supports(network);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // The lossy map equation reads the stored edges of the leaf nodes
  if (lossy)
    useVirtualLeafEdges = false;
#endif

  m_leafNodes.reserve(numNodes);
  m_nodePool.reserve(numNodes);
  double sumNodeFlow = 0.0;
  double sumTeleFlow = 0.0;

  // Every per-layer teleport term the objective adds is a teleport flow times a teleport
  // weight, or a difference of two such flows, so a network where nothing teleports
  // contributes nothing at all. Skipping the data there costs one scan and saves an
  // InfoNodeExtras per leaf node plus a per-module map lookup on every move. It is all
  // or nothing: a node that does not teleport still pays the flow its module teleports
  // away, so its own zero is not enough to leave it out.
  bool haveLayerTeleportFlow = false;
  if (isRegularizedMultilayerFlow()) {
    for (auto& nodeIt : network.nodes()) {
      if (nodeIt.second.teleportsWithinLayer && nodeIt.second.teleFlow > 0) {
        haveLayerTeleportFlow = true;
        break;
      }
    }
  }

  m_leafNodes.reserve(network.numNodes());
  for (auto& nodeIt : network.nodes()) {
    auto& networkNode = nodeIt.second;
    const double teleportFlow = networkNode.teleportsWithinLayer ? 0.0 : networkNode.teleFlow;
    auto* node = &allocNode(networkNode.flow, networkNode.id, networkNode.physicalId, networkNode.layerId);
    node->data.teleportWeight = networkNode.teleportWeight;
    node->data.teleportFlow = teleportFlow;
    node->data.exitFlow = networkNode.exitFlow;
    node->data.enterFlow = networkNode.enterFlow;
    // The tree drops self-links below, so a node whose only out-link is a self-link has
    // no out-edges there, but the flow calculation did not take it for dangling (#1182).
    // Keep the network's classification for initEnterExitFlow.
    node->dangling = network.isDangling(network.indexOfId(networkNode.id));
    // Only regularized-multilayer flow consumes layerTeleFlowData; populating it
    // unconditionally would allocate an InfoNodeExtras for every node and defeat
    // the out-of-line shrink (extras must stay null in the common case).
    if (haveLayerTeleportFlow)
      node->ensureExtras().layerTeleFlowData.emplace_back(networkNode.layerId, networkNode.teleFlow, networkNode.teleportWeight);
    // Log(1) << "Node " << node->stateId << " (" << node->layerId << "," << node->physicalId << ") data: " << node->data << ", tele-flow: " << networkNode.teleFlow << "\n";
    if (haveMetaData()) {
      auto meta = metaData.find(networkNode.id);
      if (meta != metaData.end()) {
        node->ensureExtras().metaData = meta->second;
      } else {
        node->ensureExtras().metaData = std::vector<int>(numMetaDataDimensions, -1);
      }
    }
    sumNodeFlow += networkNode.flow;
    sumTeleFlow += teleportFlow;
    m_root.addChild(node);
    m_leafNodes.push_back(node);
  }
  m_root.data.flow = sumNodeFlow;
  m_root.data.teleportFlow = sumTeleFlow;
  m_calculateEnterExitFlow = true;
  if (std::abs(sumNodeFlow - 1.0) > 1e-10)
    Console::warn(1, "Total flow on nodes differs from 1.0 by {:g}.", sumNodeFlow - 1.0);

  bool changeMarkovTime = std::abs(markovTime - 1) > 1e-3;
  if (changeMarkovTime) {
    Console::detail(1, "rescale link flow with global Markov time {:g}", markovTime);
  }

  if (variableMarkovTime) {
    Console::detail(1, "rescale link flow with variable Markov time");
    if (std::abs(variableMarkovTimeDamping - 1) > 1e-9) {
      Console::detail(1, "use variable Markov time strength {:g}", variableMarkovTimeDamping);
    }
  }

  // Self-links are left out of the optimization: they don't change enter/exit flow on modular level
  std::vector<unsigned int> outDegree(numNodes, 0);
  std::vector<unsigned int> inDegree(numNodes, 0);
  std::vector<double> entropies(numNodes, 0);
  {
    std::vector<double> sumWeight(numNodes, 0);
    network.forEachLink([&](unsigned int sourceIndex, unsigned int targetIndex, double weight, double&) {
      if (sourceIndex == targetIndex)
        return;
      ++outDegree[sourceIndex];
      ++inDegree[targetIndex];
      const double weightEntropy = infomath::plogp(weight);
      entropies[sourceIndex] -= weightEntropy;
      sumWeight[sourceIndex] += weight;
      if (isUndirectedFlow()) {
        entropies[targetIndex] -= weightEntropy;
        sumWeight[targetIndex] += weight;
      }
    });
    for (unsigned int i = 0; i < numNodes; ++i)
      entropies[i] = sumWeight[i] > 1e-9 ? (entropies[i] + infomath::plogp(sumWeight[i])) / sumWeight[i] : 0;
  }

  if (!useVirtualLeafEdges)
    m_leafEdges.reset(new InfoEdge[std::accumulate(outDegree.begin(), outDegree.end(), std::accumulate(inDegree.begin(), inDegree.end(), std::size_t { 0 }))]);
  InfoEdge* nextEdges = m_leafEdges.get();

  double maxEntropy = 0.0;
  double maxFlow = 0.0;
  double entropyRate = 0.0;
  for (unsigned int i = 0; i < numNodes; ++i) {
    InfoNode& node = *m_leafNodes[i];
    if (!useVirtualLeafEdges)
      nextEdges = node.useEdgeBlock(nextEdges, outDegree[i], inDegree[i]);
    maxEntropy = std::max(maxEntropy, entropies[i]);
    entropyRate += node.data.flow * entropies[i];
    maxFlow = std::max(maxFlow, node.data.flow);
  }

  m_entropyRate = entropyRate;
  m_maxEntropy = maxEntropy;
  m_maxFlow = maxFlow;

  double minLocalScale = variableMarkovTimeMinLocalScale;
  double damping = variableMarkovTimeDamping;

  // An undirected run reads a link a b and its opposite link b a as one link (#1264, #1366)
  double totDegree = network.sumDegree();

  // The Markov time scale of each link is maxScale over a local scale. Empty without
  // variable Markov time, and without links, where there is nothing to rescale and
  // maxFlow * totDegree = 0 would give linlog(0) = log2(0).
  double maxScale = 0.0;
  std::vector<double> localScale;
  if (variableMarkovTime && totDegree > 0) {
    // maxFlow * totDegree is the largest effective degree. With the walk's own flow it is at
    // least 1, but node weights as flow or the teleportation flow under --regularized can put
    // it below, and its log would scale the links by a negative Markov time (#1191).
    maxScale = infomath::linlog(std::max(1.0, maxFlow * totDegree), damping);
    if (damping < 0) {
      maxScale = infomath::linlog(pow(2.0, maxEntropy), -damping);
    }
    // Each link divides by a local scale floored at minLocalScale, so floor the largest one
    // there too. Otherwise, when the largest effective degree is below 2 (the default
    // minLocalScale, log2(2)), every link was scaled by less than 1, and by 0 at degree 1: two
    // disjoint links reported 0 bits, and node weights as flow left a walk without steps.
    maxScale = std::max(minLocalScale, maxScale);
    localScale.reserve(numNodes);
    for (unsigned int i = 0; i < numNodes; ++i)
      localScale.push_back(damping < 0 ? infomath::linlog(pow(2.0, entropies[i]), -damping) : infomath::linlog(std::max(minLocalScale, m_leafNodes[i]->data.flow * totDegree), damping));
  }

  if (useVirtualLeafEdges) {
    Console::detail(1, "reading the links between state nodes from their factored form");
    m_ownVirtualLeafEdges = std::make_unique<VirtualLeafEdges>(network.sharedImplicitLinks(), m_leafNodes, markovTime);
    m_virtualLeafEdges = m_ownVirtualLeafEdges.get();
    return;
  }

  // The scaled flow stays on the tree's edges and is not written back to the network, which
  // the workers of --parallel-trials share and getLinks(flow=True) reads.
  network.forEachLink([&](unsigned int sourceIndex, unsigned int targetIndex, double, double& flow) {
    if (sourceIndex == targetIndex)
      return;
    double linkFlow = flow * markovTime;
    if (!localScale.empty()) {
      // Under undirected flow a link takes the larger scale of its two ends. Keep it per link,
      // so the scale does not depend on the links listed before it.
      const double linkLocalScale = isUndirectedFlow() ? std::max(localScale[sourceIndex], localScale[targetIndex]) : localScale[sourceIndex];
      linkFlow *= maxScale / std::max(minLocalScale, linkLocalScale);
    }
    m_leafNodes[sourceIndex]->addOutEdge(*m_leafNodes[targetIndex], linkFlow);
  });
}

void InfomapBase::generateSubNetwork(InfoNode& parent, bool onlyLinkedNodes)
{
  // Store parent module
  m_root.owner = &parent;
  m_root.data = parent.data;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  m_root.lossyEntropy = parent.lossyEntropy;
  m_root.lossyFlowLogFlow = parent.lossyFlowLogFlow;
#endif

  // The place of each child among the cloned nodes, when the children without links are
  // left out. All children are cloned otherwise, in their own order.
  std::vector<unsigned int> cloneIndices;
  unsigned int numNodes = parent.childDegree();
  if (onlyLinkedNodes) {
    cloneIndices.reserve(numNodes);
    numNodes = 0;
    for (const InfoNode& node : parent) {
      if (degree(node) == 0)
        cloneIndices.push_back(NodeIndexTable::notFound);
      else
        cloneIndices.push_back(numNodes++);
    }
  }
  const bool leavesOutNodes = !cloneIndices.empty();
  m_leafNodes.resize(numNodes);
  // Reserve the pool to the exact clone count. The ramp slack is small, but the
  // recursive phase keeps many sub-Infomaps alive at once and the summed slack
  // dominates the pool RSS overhead on higher-order networks; an exact first
  // chunk removes it. Module nodes allocated later still ramp from
  // kInitialChunk, which stays tight for the tiny refined modules.
  m_nodePool.reserve(numNodes);

  // Decide whether a link stays inside the module from the module's own node
  // list, never from the neighbour's parent pointer. In the recursive partition,
  // the task that owns a neighbouring module reparents its nodes while this one
  // runs, so reading the neighbour's parent would be a data race.
  const NodeIndexTable ownNodes(parent);

  // The index of each out-link's target in this module, in iteration order, so each
  // link is looked up once.
  std::vector<unsigned int> targetIndices;
  std::vector<unsigned int> outDegree(numNodes, 0);
  std::vector<unsigned int> inDegree(numNodes, 0);
  unsigned int childIndex = 0;
  EdgeScratch edgeScratch;
  for (InfoNode& node : parent) {
    const unsigned int sourceIndex = leavesOutNodes ? cloneIndices[childIndex] : childIndex;
    for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
      unsigned int targetIndex = ownNodes.find(edge.neighbour);
      if (leavesOutNodes && targetIndex != NodeIndexTable::notFound)
        targetIndex = cloneIndices[targetIndex];
      targetIndices.push_back(targetIndex);
      if (targetIndex != NodeIndexTable::notFound) {
        ++outDegree[sourceIndex];
        ++inDegree[targetIndex];
      }
    }
    ++childIndex;
  }

  Console::detail(1, "generate sub network with {} nodes", numNodes);

  m_leafEdges.reset(new InfoEdge[std::accumulate(outDegree.begin(), outDegree.end(), std::accumulate(inDegree.begin(), inDegree.end(), std::size_t { 0 }))]);
  InfoEdge* nextEdges = m_leafEdges.get();

  childIndex = 0;
  for (InfoNode& node : parent) {
    node.index = childIndex;
    const unsigned int cloneIndex = leavesOutNodes ? cloneIndices[childIndex] : childIndex;
    ++childIndex;
    if (cloneIndex == NodeIndexTable::notFound)
      continue;
    auto* clonedNode = &allocNode(node);
    clonedNode->initClean();
    nextEdges = clonedNode->useEdgeBlock(nextEdges, outDegree[cloneIndex], inDegree[cloneIndex]);
    m_root.addChild(clonedNode);
    m_leafNodes[cloneIndex] = clonedNode;
  }

  // Clone the links inside the module
  auto targetIndex = targetIndices.cbegin();
  childIndex = 0;
  for (InfoNode& node : parent) {
    const unsigned int sourceIndex = leavesOutNodes ? cloneIndices[childIndex] : childIndex;
    for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
      if (*targetIndex != NodeIndexTable::notFound)
        m_leafNodes[sourceIndex]->addOutEdge(*m_leafNodes[*targetIndex], edge.flow);
      ++targetIndex;
    }
    ++childIndex;
  }
}

void InfomapBase::init()
{
  Log(3) << "InfomapBase::init()...\n";

  if (m_calculateEnterExitFlow && isMainInfomap())
    initEnterExitFlow();

  initNetwork();

  // The one-module partition's codelength, not the bare root's. They differ by any
  // partition-level term the objective charges, and the collapse below installs this
  // value verbatim on a tree that does have one module -- so a reference without the
  // term made `Relative savings` compare two different objectives, and made a
  // collapsed run report a number its own tree does not evaluate to (#1020). No
  // effect unless such a term is configured: with --preferred-number-of-modules
  // unset the cost is identically zero.
  m_oneLevelCodelength = calcCodelength(m_root) + calcTreeCodelengthCost(1);
  Console::detail(1, "one-level codelength: {}", logText(m_oneLevelCodelength));
}

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
bool InfomapBase::isLossyNoiseModule(const InfoNode& module) const
{
  // A module is noise iff its naming overhead exceeds the priced dynamics it covers.
  const double loss = infomath::plogp(module.data.flow) - module.lossyFlowLogFlow;
  return loss > lossyLambda * module.lossyEntropy + 1e-12;
}

std::vector<unsigned int> InfomapBase::noiseTopModules() const
{
  std::vector<unsigned int> noise;
  if (!lossy)
    return noise;
  unsigned int index = 1;
  for (const InfoNode& module : m_root) {
    if (isLossyNoiseModule(module))
      noise.push_back(index);
    ++index;
  }
  return noise;
}
#endif

// ===================================================
// Run: *
// ===================================================

namespace {
  // The path to each leaf node in the order of the tree. The leaves of a module follow each
  // other and differ only in the last step, so the path is kept once per module.
  class LeafPaths {
  public:
    bool empty() const noexcept { return m_nodeIds.empty(); }

    void reserve(unsigned int numLeafs) { m_nodeIds.reserve(numLeafs); }

    void add(const InfoNode& leaf, const Path& path)
    {
      if (m_modules.empty() || m_lastParent != leaf.parent)
        m_modules.push_back({ path, static_cast<unsigned int>(m_nodeIds.size()) });
      m_lastParent = leaf.parent;
      m_nodeIds.push_back(leaf.stateId);
    }

    NodePaths toNodePaths() const
    {
      NodePaths paths;
      paths.reserve(m_nodeIds.size());
      for (std::size_t i = 0; i < m_modules.size(); ++i) {
        Path path = m_modules[i].pathToFirstLeaf;
        const auto end = i + 1 < m_modules.size() ? m_modules[i + 1].firstLeaf : m_nodeIds.size();
        for (std::size_t leaf = m_modules[i].firstLeaf; leaf < end; ++leaf) {
          paths.emplace_back(m_nodeIds[leaf], path);
          ++path.back();
        }
      }
      return paths;
    }

  private:
    struct Module {
      Path pathToFirstLeaf;
      unsigned int firstLeaf;
    };
    std::vector<unsigned int> m_nodeIds;
    std::vector<Module> m_modules;
    const InfoNode* m_lastParent = nullptr;
  };
} // namespace

void InfomapBase::hierarchicalPartition()
{
  Console::detail(1, "hierarchical partition");

  const auto depth = maxTreeDepth();
  if (depth > 2) {
    Console::detail(1, "continuing from a tree with {} levels", depth);
    // There was no coarse-tuning, so no leaf node has a sub-module
    m_searchedModules = {};
    storeSubModules();

    if (fastHierarchicalSolution == 0) {
      Console::detail(1, "removing sub modules");
      removeSubModules(true);
      m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
    }

    else if (fastHierarchicalSolution == 1) {
      Log::ScopedSilentRestore restoreSilent(isMainInfomap() && !Log::isThreadMuted());

      double codelengthBefore = 0.0;
      double codelengthAfter = 0.0;

      // Fine-tune only modules whose children are all leaf modules. Testing the first
      // child is not enough on a ragged tree: a module with a leaf module first and a
      // deeper module or a lone leaf next would size its buffers by the wrong leaf
      // count and write past them (#1216).
      const auto isModuleOfLeafModules = [](const InfoNode& module) {
        if (module.isLeaf())
          return false;
        for (const InfoNode& child : module) {
          if (!child.isLeafModule())
            return false;
        }
        return true;
      };

      for (InfoNode& module : m_root.infomapTree()) {
        if (isModuleOfLeafModules(module)) {
          codelengthBefore += module.codelength;
          unsigned int numLeafs = 0;
          for (auto& leafModule : module) {
            numLeafs += leafModule.childDegree();
          }

          std::vector<unsigned int> modules(numLeafs);
          std::vector<InfoNode*> leafs(numLeafs);

          unsigned int i = 0;
          for (auto it = module.begin_tree(); !it.isEnd(); ++it) {
            if (it->isLeaf()) {
              modules[i] = it.moduleIndex();
              leafs[i] = it.current();
              ++i;
            }
          }

          module.replaceChildrenWithGrandChildren();

          auto& subInfomap = getSubInfomap(module).initNetwork(module);

          subInfomap.initPartition(modules);

          // Run two-level partition + find hierarchically super modules (skip recursion).
          // Free the sub-Infomap on interrupt before unwinding (issue #412).
          try {
            subInfomap.setOnlySuperModules(true).run();
          } catch (const InterruptionError&) {
            module.disposeInfomap();
            throw;
          }

          // Group the leaves by their module in the sub-Infomap. The leaf's index is not
          // that module: it can keep the id of an earlier aggregation level, so leaves in
          // one module carried different ids, and each id got a copy of the whole module's
          // flow (#1347).
          std::vector<const InfoNode*> subLeafModules(numLeafs);
          i = 0;
          for (auto& subLeafPtr : subInfomap.leafNodes()) {
            subLeafModules[i] = subLeafPtr->parent;
            ++i;
          }

          // Create new sub modules
          module.releaseChildren();

          // One sub module is the module itself: wrapping the leaves in it left a module
          // with a single child, a codebook with one codeword that the recursion below
          // never questions, and that the dissolve pass cannot remove under
          // --preferred-number-of-modules (#1356). Keep the leaves as the module's children.
          const bool oneSubModule = std::all_of(subLeafModules.begin(), subLeafModules.end(), [&](const InfoNode* subModule) { return subModule == subLeafModules[0]; });
          if (oneSubModule) {
            for (InfoNode* leaf : leafs)
              module.addChild(leaf);
          }

          std::unordered_map<const InfoNode*, InfoNode*> subModules;
          for (unsigned int j = 0; j < numLeafs && !oneSubModule; ++j) {
            InfoNode* leaf = leafs[j];
            const InfoNode& subModule = *subLeafModules[j];
            auto inserted = subModules.emplace(&subModule, nullptr);
            if (inserted.second) {
              InfoNode& newModule = allocNode(subModule.data);
              copyModuleAggregates(newModule, subModule);
              newModule.index = static_cast<unsigned int>(subModules.size() - 1);
              module.addChild(&newModule);
              inserted.first->second = &newModule;
            }
            inserted.first->second->addChild(leaf);
          }
          module.disposeInfomap();
          module.codelength = calcCodelength(module);
          codelengthAfter += module.codelength;
        }
      }

      restoreSilent.restore();

      const double diffCodelength = codelengthBefore - codelengthAfter;
      Console::detail(1, "fine-tune bottom modules: improvement {:g}% {} codelength {}", (codelengthBefore < 1e-16 ? 0.0 : diffCodelength / codelengthBefore * 100), Console::arrow(), logText(codelengthAfter));

      // The recursion below starts from m_hierarchicalCodelength and the leaf modules'
      // codelength terms. Both still describe the seed tree, and the new sub modules have
      // no term at all, so re-score the fine-tuned tree.
      m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
    }

    recursivePartition();
    dissolveUnprofitableModules();
    // -F keeps the seed's upper levels, and only modules of leaf modules were fine-tuned
    // above, so a seeded sub-tree may code worse than its module flat (#1356). After the
    // dissolve pass, which can do better by lifting one level than by removing them all,
    // and once more after it, for the levels a flattened module no longer pays for.
    if (fastHierarchicalSolution == 1 && flattenUnprofitableModules() > 0)
      dissolveUnprofitableModules();
    return;
  }

  partition();

  if (numTopModules() == 1 || numTopModules() == numLeafNodes()) {
    Console::detail(1, "trivial partition, skipping hierarchical search");
    return;
  }

  if (numTopModules() > preferredNumberOfModules) {
    findHierarchicalSuperModules();
  }

  if (onlySuperModules) {
    removeSubModules(true);
    m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
    return;
  }

  if (fastHierarchicalSolution >= 2) {
    // FIXME Calculate individual module codelengths and store on the modules?
    return;
  }

  // The recursive search below starts over from the super modules and can end above the
  // super-level tree it threw away (#837). Keep that tree and its codelength to fall back on.
  LeafPaths superLevelTree;
  double superLevelCodelength = 0.0;
  if (fastHierarchicalSolution == 0) {
    superLevelCodelength = m_hierarchicalCodelength;
    superLevelTree.reserve(numLeafNodes());
    for (auto it(iterLeafNodes()); !it.isEnd(); ++it)
      superLevelTree.add(*it, it.path());
    removeSubModules(true);
    m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
  }

  // The recursion searches a copy of one module at a time, and the largest can hold nearly
  // the whole network. The buffers of the search above are not used beside it.
  m_optimizer->releaseSearchBuffers();

  recursivePartition();
  dissolveUnprofitableModules();

  if (!superLevelTree.empty() && m_hierarchicalCodelength > superLevelCodelength + minimumCodelengthImprovement) {
    Console::detail(1, "recursive: codelength {} above the super-level tree's {}, restoring it", logText(m_hierarchicalCodelength), logText(superLevelCodelength));
    initTree(superLevelTree.toNodePaths());
  }
}

void InfomapBase::partition()
{
  std::vector<std::string> prettyCompression;
  Console().section("Optimization");
  auto progress = Console().progress("Two-level");
  progress.update("working…");
  double initialCodelength = m_oneLevelCodelength;
  double oldCodelength = initialCodelength;

  m_tuneIterationIndex = 0;
  m_haveSuperModuleSearch = false;
  m_fineTuned = {};
  m_searchedModules = {};
  // A single node is never moved, so findTopModulesRepeatedly never initialises the
  // objective's terms for it, and the run reported 0 instead of the codelength of the
  // tree it returns, including the term for the number of modules (#1293).
  // It also never reaches consolidateModules, so the node stayed a child of the root
  // while every node of a larger network ends in a module of its own, which is also
  // how its tree reads back (#1316). Consolidating gives it that module.
  if (numTopModules() == 1 && !haveModules()) {
    setActiveNetworkFromLeafs();
    initPartition();
    consolidateModules(false);
  }
  if (multilayerLayerwiseStart && m_ownVirtualLeafEdges != nullptr && !haveModules())
    findTopModulesWithinLayers();
  findTopModulesRepeatedly(levelAggregationLimit);

  double newCodelength = getCodelength();
  double compression = oldCodelength < 1e-16 ? 0.0 : (oldCodelength - newCodelength) / oldCodelength;
  prettyCompression.push_back(logPercent(compression * 100));
  oldCodelength = newCodelength;
  if (isLogVisible())
    progress.update(fmt::format(FMT_STRING("working… codelength {} · {} modules"), logText(getCodelength()), numTopModules()));

  bool doFineTune = true;
  bool coarseTuned = false;
  while (numTopModules() > 1 && (m_tuneIterationIndex + 1) != tuneIterationLimit) {
    ++m_tuneIterationIndex;
    if (doFineTune) {
      Log(3) << "\n";
      unsigned int numEffectiveLoops = fineTune();
      if (numEffectiveLoops > 0) {
        Console::detail(1, 3, "fine-tune: done in {} effective loops {} codelength {}, {} modules", numEffectiveLoops, Console::arrow(), codelengthText(), numTopModules());
        // Continue to merge fine-tuned modules
        findTopModulesRepeatedly(levelAggregationLimit);
      } else {
        Console::detail(1, 3, "fine-tune: no improvement");
      }
    } else {
      coarseTuned = true;
      if (!noCoarseTune) {
        Log(3) << "\n";
        unsigned int numEffectiveLoops = coarseTune();
        if (numEffectiveLoops > 0) {
          Console::detail(1, 3, "coarse-tune: done in {} effective loops {} codelength {}, {} modules", numEffectiveLoops, Console::arrow(), codelengthText(), numTopModules());
          // Continue to merge fine-tuned modules
          findTopModulesRepeatedly(levelAggregationLimit);
        } else {
          Console::detail(1, 3, "coarse-tune: no improvement");
        }
      }
    }
    newCodelength = getCodelength();
    compression = oldCodelength < 1e-16 ? 0.0 : (oldCodelength - newCodelength) / oldCodelength;
    bool isImprovement = newCodelength <= oldCodelength - minimumCodelengthImprovement && newCodelength < oldCodelength - initialCodelength * minimumRelativeTuneIterationImprovement;
    if (isImprovement) {
      oldCodelength = newCodelength;
    } else if (coarseTuned) {
      // Neither fine-tuning nor coarse-tuning shortens the code any more
      if (!isMainInfomap() || mergeSuperModules() == 0)
        break;
      // Tuning starts over from the merged modules
      newCodelength = getCodelength();
      compression = oldCodelength < 1e-16 ? 0.0 : (oldCodelength - newCodelength) / oldCodelength;
      oldCodelength = newCodelength;
      coarseTuned = false;
      doFineTune = false; // Flipped below, so fine-tune next
    }
    prettyCompression.push_back(logPercent(compression * 100));
    if (isLogVisible())
      progress.update(fmt::format(FMT_STRING("working… codelength {} · {} modules"), logText(getCodelength()), numTopModules()));
    doFineTune = !doFineTune;
  }

  m_fineTuned = {};
  storeSubModules();
  m_searchedModules = {};

  std::string nonTrivialSummary;
  if (m_numNonTrivialTopModules != numTopModules())
    nonTrivialSummary = fmt::format(FMT_STRING(" ({} non-trivial)"), m_numNonTrivialTopModules);
  if (isLogVisible())
    progress.finish(fmt::format(FMT_STRING("{} {} codelength {}, {} modules{}"), compressionSummary(prettyCompression), Console::arrow(), logText(getCodelength()), numTopModules(), nonTrivialSummary));
#if INFOMAP_CHECK_INVARIANTS
  checkPartitionCodelength();
#endif
  const bool regularizedPriorOnly = usesRegularizedFlow() && network().numLinks() == 0;
  double oneModuleCodelength = getOneLevelCodelength();
  // Modules of single nodes score 0 on the meta-data term, so a meta-data run can end
  // with only those, above the one-level codelength (#1320). On the map term they often
  // tie with one module up to rounding, so only a margin beyond that counts.
  const bool metaSingletonsAboveOneModule = isMainInfomap() && haveMetaData() && getCodelength() > oneModuleCodelength + minimumCodelengthImprovement;
  if (!preferModularSolution && preferredNumberOfModules == 0 && (haveNonTrivialModules() || regularizedPriorOnly || metaSingletonsAboveOneModule) && getCodelength() > oneModuleCodelength) {
    Console::detail(1, "worse codelength than one-level, putting all nodes in one module");

    // Create new single module between modules and root
    auto& module = root().replaceChildrenWithOneNode();
    // TODO: Extract copying from root and resetting index to a method, also copy metadata?
    module.data = m_root.data;
    module.physicalNodes = m_root.physicalNodes;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    module.lossyEntropy = m_root.lossyEntropy;
    module.lossyFlowLogFlow = m_root.lossyFlowLogFlow;
#endif
    module.index = 0;
    for (auto& node : module) {
      node.index = 0;
    }
    module.codelength = oneModuleCodelength;
    m_hierarchicalCodelength = oneModuleCodelength;
    // calcCodelengthOnTree(root(), true);
    m_root.codelength = 0.0;
    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

    // The objective still holds the discarded partition's terms, which the run reports as
    // its index and meta-data codelengths. With one trial no best-tree restore rebuilds
    // them, so move the objective to one module too. Callers of a sub-search read only
    // its tree and codelengths.
    if (isMainInfomap()) {
      setActiveNetworkFromLeafs();
      initPartitionFrom(std::vector<unsigned int>(numLeafNodes(), 0));
    }

  } else {
    // Set consolidated cluster index on nodes and modules, and calculate the codelength of
    // each module
    if (indexTwoLevelTree()) {
      for (auto& module : m_root)
        module.codelength = calcCodelength(module);
    } else {
      for (auto clusterIt = m_root.begin_tree(); !clusterIt.isEnd(); ++clusterIt) {
        clusterIt->index = clusterIt.moduleIndex();
      }
      calcCodelengthOnTree(root(), false);
    }
    m_root.codelength = getIndexCodelength();
    m_hierarchicalCodelength = getCodelength();
  }

  checkInvariants(m_root, "the two-level partition");
}

void InfomapBase::restoreHardPartition()
{
  // Collect all leaf nodes in a separate sequence to be able to iterate independent of tree structure
  std::vector<InfoNode*> leafNodes(numLeafNodes());
  unsigned int leafIndex = 0;
  for (InfoNode& node : m_root.infomapTree()) {
    if (node.isLeaf()) {
      leafNodes[leafIndex] = &node;
      ++leafIndex;
    }
  }
  // Expand all children
  unsigned int numExpandedChildren = 0;
  unsigned int numExpandedNodes = 0;
  for (InfoNode* node : leafNodes) {
    ++numExpandedNodes;
    numExpandedChildren += node->expandChildren();
    // A hard module directly under the root, as every one is under --no-infomap, stays a
    // module. Replaced by its nodes there, the partition it was part of would be lost.
    if (!node->parent->isRoot())
      node->replaceWithChildren();
  }

  // Swap back original leaf nodes
  m_originalLeafNodes.swap(m_leafNodes);

  Console::detail(1, "expanded {} hard modules to {} original nodes", numExpandedNodes, numExpandedChildren);
}

// ===================================================
// Run: Init: *
// ===================================================

void InfomapBase::initEnterExitFlow()
{
  // Not done in Bayesian
  // TODO: Skip this, always add enter/exit/tele flow from flow calculator
  // Calculate enter/exit
  double alpha = teleportationProbability;
  double beta = 1.0 - alpha;
  EdgeScratch edgeScratch;

  for (auto* n : m_leafNodes) {
    n->data.enterFlow = n->data.exitFlow = 0.0;
  }
  // Under --regularized the flow calculator sets each node's teleportation flow and weight,
  // and the enter and exit flow are its links plus the teleportation to and from other nodes,
  // as the module terms in aggregateFlowValuesFromLeafToRoot() and the optimizer price them.
  // Taking them from the node flow instead, less self-teleportation, agrees with that only
  // when the node flow is the walk's own. With node weights as flow, a Markov time other than
  // 1 or variable Markov time it is not, and modules got negative enter flow (#1191), exit
  // flow the walk does not have (#1231), and a restored tree a different codelength than the
  // search gave it (#1189).
  if (usesRegularizedFlow()) {
    const double sumTeleportFlow = m_root.data.teleportFlow;
    const bool undirectedLinks = isUndirectedClustering();
    // Regularized multilayer flow teleports within a layer, so a node's teleportation
    // enter flow comes from the other nodes in its layer (#1287).
    std::map<unsigned int, double> layerTeleportFlow;
    for (const auto* n : m_leafNodes) {
      for (const auto& layerData : n->layerTeleFlowData())
        layerTeleportFlow[layerData.layerId] += layerData.teleportFlow;
    }
    for (auto* n : m_leafNodes) {
      auto& node = *n;
      for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
        if (undirectedLinks) {
          double halfFlow = edge.flow / 2;
          node.data.exitFlow += halfFlow;
          edge.neighbour->data.exitFlow += halfFlow;
          node.data.enterFlow += halfFlow;
          edge.neighbour->data.enterFlow += halfFlow;
        } else {
          node.data.exitFlow += edge.flow;
          edge.neighbour->data.enterFlow += edge.flow;
        }
      }
      node.data.exitFlow += node.data.teleportFlow * (1.0 - node.data.teleportWeight);
      node.data.enterFlow += (sumTeleportFlow - node.data.teleportFlow) * node.data.teleportWeight;
      for (const auto& layerData : node.layerTeleFlowData()) {
        node.data.exitFlow += layerData.teleportFlow * (1.0 - layerData.teleportWeight);
        node.data.enterFlow += (layerTeleportFlow[layerData.layerId] - layerData.teleportFlow) * layerData.teleportWeight;
      }
    }
    return;
  }
  // Per run: a second run on this instance, or a --parallel-trials worker's next
  // trial, would otherwise count the dangling flow again (#1201).
  m_sumDanglingFlow = 0.0;
  if (!isUndirectedClustering()) {
    for (auto* n : m_leafNodes) {
      auto& node = *n;
      node.data.teleportFlow = alpha * node.data.flow;
      // Set by generateSubNetwork from the network, which still has the self-links
      if (node.dangling) {
        node.data.teleportFlow = node.data.flow;
        m_sumDanglingFlow += node.data.flow;
      }
    }
    for (auto* n : m_leafNodes) {
      auto& node = *n;
      for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
        // Self-links not included here, should not add to enter and exit flow in its enclosing module
        node.data.exitFlow += edge.flow;
        edge.neighbour->data.enterFlow += edge.flow;
      }
      if (recordsTeleportation()) {
        const double danglingFlow = node.dangling ? node.data.flow : 0.0;
        // Don't let self-teleportation add to the enter/exit flow (i.e. multiply with (1.0 - node.data.teleportWeight))
        node.data.exitFlow += (alpha * node.data.flow + beta * danglingFlow) * (1.0 - node.data.teleportWeight);
        node.data.enterFlow += (alpha * (1.0 - node.data.flow) + beta * (m_sumDanglingFlow - danglingFlow)) * node.data.teleportWeight;
      }
    }
  } else {
    for (auto* n : m_leafNodes) {
      auto& node = *n;
      node.data.teleportFlow = alpha * node.data.flow;
      if (node.dangling) {
        node.data.teleportFlow = node.data.flow;
      }
      for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
        // Self-links not included here, should not add to enter and exit flow in its enclosing module
        double halfFlow = edge.flow / 2;
        node.data.exitFlow += halfFlow;
        edge.neighbour->data.exitFlow += halfFlow;
        node.data.enterFlow += halfFlow;
        edge.neighbour->data.enterFlow += halfFlow;
      }
    }
  }
}

// Aggregate node and enter/exit flow to all tree nodes
void InfomapBase::aggregateFlowValuesFromLeafToRoot()
{
  for (auto& node : root().infomapTree()) {
    if (!node.isLeaf()) {
      node.data = {};
    }
  }

  // Aggregate flow from leaf nodes to root node
  unsigned int numLevels = 0;
  for (auto it = root().begin_post_depth_first(); !it.isEnd(); ++it) {
    auto& node = *it;
    if (!node.isRoot()) {
      node.parent->data.flow += node.data.flow;
      node.parent->data.teleportFlow += node.data.teleportFlow;
      node.parent->data.teleportWeight += node.data.teleportWeight;
    }
    // Don't aggregate enter and exit flow
    if (!node.isLeaf()) {
      node.index = it.depth(); // Use index to store the depth on modules
      node.data.enterFlow = 0.0;
      node.data.exitFlow = 0.0;
    } else
      numLevels = std::max(numLevels, it.depth());
  }

  if (std::abs(root().data.flow - 1.0) > 1e-10) {
    Console::warn(1, "Aggregated flow is not exactly 1.0, but {:.10g}.", root().data.flow);
  }

  // Aggregate enter and exit flow between modules
  EdgeScratch edgeScratch;
  for (auto& leafNode : m_leafNodes) {
    auto& leafNodeSource = *leafNode;
    for (const InfoEdge& edge : outEdges(leafNodeSource, edgeScratch)) {
      auto* leafNodeTarget = edge.neighbour;
      double linkFlow = edge.flow;
      double halfFlow = linkFlow / 2;

      InfoNode* node1 = leafNodeSource.parent;
      InfoNode* node2 = leafNodeTarget->parent;

      if (node1 == node2)
        continue;

      // First aggregate link flow until equal depth
      while (node1->index > node2->index) {
        if (isUndirectedClustering()) {
          node1->data.exitFlow += halfFlow;
          node1->data.enterFlow += halfFlow;
        } else {
          node1->data.exitFlow += linkFlow;
        }
        node1 = node1->parent;
      }
      while (node2->index > node1->index) {
        if (isUndirectedClustering()) {
          node2->data.enterFlow += halfFlow;
          node2->data.exitFlow += halfFlow;
        } else {
          node2->data.enterFlow += linkFlow;
        }
        node2 = node2->parent;
      }

      // Then aggregate link flow until equal parent
      while (node1 != node2) {
        if (isUndirectedClustering()) {
          node1->data.exitFlow += halfFlow;
          node1->data.enterFlow += halfFlow;
          node2->data.enterFlow += halfFlow;
          node2->data.exitFlow += halfFlow;
        } else {
          node1->data.exitFlow += linkFlow;
          node2->data.enterFlow += linkFlow;
        }
        node1 = node1->parent;
        node2 = node2->parent;
      }
    }
  }
  if (recordsTeleportation()) {
    Console::detail(1, "aggregating enter/exit flow for recorded teleportation, sum teleFlow {:g}", m_root.data.teleportFlow);

    for (auto& node : m_root.infomapTree()) {
      if (!node.isLeaf()) {
        // Don't code self-teleportation

        node.data.enterFlow += (m_root.data.teleportFlow - node.data.teleportFlow) * node.data.teleportWeight;
        node.data.exitFlow += node.data.teleportFlow * (1.0 - node.data.teleportWeight);
      }
    }
  }
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  // Regularized multilayer flow teleports within each layer, and the leaf nodes carry that
  // teleportation per layer, not in teleportFlow. A module M sends T_{M,l} (W_l - W_{M,l}) out
  // of layer l and receives (T_l - T_{M,l}) W_{M,l} there, as the optimizer prices it. Without
  // these terms, a tree deeper than two levels read back below the codelength the search
  // reported for it (#1022). The module keeps its per-layer sums, as consolidateModules leaves
  // them, for an optimizer that continues from this tree.
  std::unordered_map<InfoNode*, std::map<unsigned int, LayerTeleFlowData>> moduleLayerTeleFlow;
  std::map<unsigned int, LayerTeleFlowData> layerTeleFlow;
  for (const auto* leafNode : m_leafNodes) {
    for (const auto& layerData : leafNode->layerTeleFlowData()) {
      layerTeleFlow[layerData.layerId] += layerData;
      for (auto* module = leafNode->parent; module != nullptr && !module->isRoot(); module = module->parent) {
        auto& moduleLayerData = moduleLayerTeleFlow[module][layerData.layerId];
        moduleLayerData.layerId = layerData.layerId;
        moduleLayerData += layerData;
      }
    }
  }
  for (auto& moduleIt : moduleLayerTeleFlow) {
    auto& module = *moduleIt.first;
    auto& moduleLayerTele = module.ensureExtras().layerTeleFlowData;
    moduleLayerTele.clear();
    for (const auto& layerIt : moduleIt.second) {
      const auto& moduleLayerData = layerIt.second;
      const auto& layerData = layerTeleFlow[layerIt.first];
      module.data.exitFlow += moduleLayerData.teleportFlow * (layerData.teleportWeight - moduleLayerData.teleportWeight);
      module.data.enterFlow += (layerData.teleportFlow - moduleLayerData.teleportFlow) * moduleLayerData.teleportWeight;
      moduleLayerTele.push_back(moduleLayerData);
    }
  }
#endif
}

double InfomapBase::calcCodelengthOnTree(InfoNode& root, bool includeRoot) const
{
  double totalCodelength = 0.0;
  // Calculate enter/exit flow (assuming 0 by default)
  for (auto& node : root.infomapTree()) {
    if (node.isLeaf() || (!includeRoot && node.isRoot()))
      continue;
    node.codelength = calcCodelength(node);
    totalCodelength += node.codelength;
  }
  // Added to the total only, never written into a node's codelength: the term
  // belongs to the partition, and the two callers that pass includeRoot=false do
  // so for the per-node side effect and discard this return value (#1021).
  return totalCodelength + calcTreeCodelengthCost(root.childDegree());
}

// ===================================================
// Run: Partition: *
// ===================================================

void InfomapBase::setActiveNetworkFromChildrenOfRoot()
{
  m_moduleNodes.resize(m_root.childDegree());
  unsigned int i = 0;
  for (auto& node : m_root)
    m_moduleNodes[i++] = &node;
  m_activeNetwork = &m_moduleNodes;
}

void InfomapBase::findTopModulesRepeatedly(unsigned int maxLevels)
{
  std::vector<std::string> passList; // "<nodes>*<loops>" per aggregation pass, for the -v trace
  Log(3).print("\nIteration {}:\n", m_tuneIterationIndex + 1);
  // Modules from a cluster file or an initial partition take the place of the modules that
  // the first pass over the leaf nodes would have built, so moving them is a merge level: no
  // first-loop rule, and the merge levels' pass limit. Only singleton start modules are leaves.
  const bool startsFromGivenModules = m_tuneIterationIndex == 0 && isMainInfomap() && haveModules() && numTopModules() < numLeafNodes();
  m_aggregationLevel = startsFromGivenModules ? 1 : 0;
  unsigned int numLevelsConsolidated = depthOfFirstLeaf() - 1;
  bool isFirstPass = true;
  if (maxLevels == 0)
    maxLevels = std::numeric_limits<unsigned int>::max();

  std::string initialCodelength;

  // Reapply core algorithm on modular network, replacing modules with super modules
  while (numTopModules() > 1 && numLevelsConsolidated != maxLevels) {
    if (haveModules())
      setActiveNetworkFromChildrenOfRoot();
    else
      setActiveNetworkFromLeafs();
    initPartition();
    if (isFirstPass) {
      initialCodelength = codelengthText();
      isFirstPass = false;
    }

    const auto numActiveBeforeMove = activeNetwork().size();
    Log(3).print("Level {} (codelength: {}): Moving {} nodes... ", numLevelsConsolidated + 1, codelengthText(), activeNetwork().size()) << std::flush;
    // Core loop, merging modules
    unsigned int numOptimizationLoops = optimizeActiveNetwork();

    if (isLogVisible())
      passList.push_back(fmt::format(FMT_STRING("{}*{}"), numActiveBeforeMove, numOptimizationLoops));
    Log(3).print("done! -> codelength {} in {} modules.\n", codelengthText(), numActiveModules());

    // If no improvement, revert codelength terms to the last consolidated state. A pass that
    // merges nothing leaves the partition as it was, but rescoring it can shave a few ULPs off
    // the codelength, which would count as an improvement and buy another identical pass.
    // Metadata rescoring can drift down indefinitely (#1134), so such a pass always ends here.
    const bool mergedNothing = numActiveModules() == numActiveBeforeMove;
    // A merge level that puts every module of the main search in one module would end the
    // search: the tune iterations only run on two or more modules. On networks with a few
    // large groups and heavy mixing, one module is shorter than the modules this level
    // starts from but longer than the groups, which tuning those modules can reach. So the
    // main search keeps the modules, unless they are all single nodes, and tunes on. The
    // end of partition() still returns one module if that is shorter.
    const bool collapsedToOneModule = isMainInfomap() && numActiveModules() == 1 && numTopModules() < numLeafNodes();
    if (haveModules() && restoreConsolidatedOptimizationPointIfNoImprovement(mergedNothing || collapsedToOneModule)) {
      Log(3).print("-> Restored to codelength {} in {} modules.\n", codelengthText(), numTopModules());
      break;
    }

    // Consolidate modules
    bool replaceExistingModules = haveModules();
    consolidateModules(replaceExistingModules);
    checkInvariants(m_root, "consolidating modules");
    ++numLevelsConsolidated;
    ++m_aggregationLevel;
  }
  m_aggregationLevel = 0;
  gatherTopModules();

  m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

  Console::detail(1, 2, "iter {}: codelength {} {} {}, {} modules ({} non-trivial); passes ({}*loops): {}", m_tuneIterationIndex + 1, initialCodelength, Console::arrow(), codelengthText(), numTopModules(), m_numNonTrivialTopModules, m_isCoarseTune ? "modules" : "nodes", io::stringify(passList, ", "));
}

void InfomapBase::gatherTopModules()
{
  constexpr std::size_t minFreeNodes = 10000;
  if (m_nodePool.freeCount() < std::max<std::size_t>(minFreeNodes, numLeafNodes() / 8) || !haveModules())
    return;
  std::vector<InfoNode*> modules;
  modules.reserve(numTopModules());
  for (InfoNode& module : m_root) {
    module.index = static_cast<unsigned int>(modules.size());
    modules.push_back(&module);
  }
  m_nodePool.startChunk(modules.size());
  std::vector<InfoNode*> oldModules = modules;
  for (auto& module : modules) {
    InfoNode& old = *module;
    module = m_nodePool.allocInNewChunk();
    module->m_pool = &m_nodePool;
    old.moveTo(*module);
  }
  // The old nodes still hold the index that their neighbours need
  for (InfoNode* module : modules) {
    for (auto& e : module->outEdges())
      e.neighbour = modules[e.neighbour->index];
    for (auto& e : module->inEdges())
      e.neighbour = modules[e.neighbour->index];
  }
  for (InfoNode* module : oldModules)
    m_nodePool.free(module);
  m_nodePool.releaseEmptyChunks();
  setActiveNetworkFromChildrenOfRoot();
}

// The first part of a search with --multilayer-layerwise-start: find modules as
// findTopModulesRepeatedly() does, but let a node join the modules of its own layer only.
//
// A state node has links to its own layer, which are its intra-layer links, and by
// relaxation to the other layers of its physical node. While every module lies within one
// layer, all flow between a node and a module of its layer is on the intra-layer links, so
// they price a move exactly: every other link leaves the node's module before the move and
// after it, and that flow is in the node's enter and exit flow already. A sweep then reads
// the intra-layer links instead of that many links times the number of layers.
//
// The modules found have the edges of their layers only. They are built again from the
// leaf nodes with all edges, for the search to go on from them across the layers.
void InfomapBase::findTopModulesWithinLayers()
{
  struct WithinLayers {
    explicit WithinLayers(bool& flag) : m_flag(flag) { m_flag = true; }
    ~WithinLayers() { m_flag = false; }
    WithinLayers(const WithinLayers&) = delete;
    WithinLayers& operator=(const WithinLayers&) = delete;
    bool& m_flag;
  };
  {
    WithinLayers withinLayers(m_searchesWithinLayers);
    findTopModulesRepeatedly(levelAggregationLimit);
  }
  Console::detail(1, 2, "within the layers: codelength {}, {} modules", io::stringify(*this), numTopModules());

#if INFOMAP_CHECK_INVARIANTS
  const double codelengthWithinLayers = getCodelength();
#endif
  moveLeafNodesToTopModules();
#if INFOMAP_CHECK_INVARIANTS
  // The same modules, now priced on all edges
  checkCodelength(codelengthWithinLayers, getCodelength(), "the search within the layers");
#endif
  removeTopModulesOfLeafNodes();
  consolidateModules(false);
  checkInvariants(m_root, "the search within the layers");
}

void InfomapBase::moveLeafNodesToTopModules()
{
  setActiveNetworkFromLeafs();

  // Make sure module nodes have correct index //TODO: Assume always correct here?
  unsigned int moduleIndex = 0;
  std::vector<FlowData> moduleFlow;
  moduleFlow.reserve(numTopModules());
  for (auto& module : m_root) {
    module.index = moduleIndex++;
    moduleFlow.push_back(module.data);
  }

  // Put leaf modules in existing modules
  std::vector<unsigned int> modules(numLeafNodes());
  for (unsigned int i = 0; i < numLeafNodes(); ++i) {
    modules[i] = m_leafNodes[i]->parent->index;
  }
  initPartitionFrom(modules, moduleFlow);
}

bool InfomapBase::indexTwoLevelTree() noexcept
{
  unsigned int moduleIndex = 0;
  for (auto& module : m_root)
    module.index = moduleIndex++;
  m_root.index = 0;
  for (InfoNode* leaf : m_leafNodes) {
    if (leaf->parent->parent != &m_root)
      return false;
    leaf->index = leaf->parent->index;
  }
  return true;
}

void InfomapBase::removeTopModulesOfLeafNodes() noexcept
{
  for (InfoNode* leaf : m_leafNodes)
    leaf->parent = &m_root;
  for (InfoNode* module = m_root.firstChild; module != nullptr;) {
    InfoNode* next = module->next;
    module->destroyLifted();
    module = next;
  }
  m_root.releaseChildren();
}

void InfomapBase::leaveOutSettledLeafs(const std::vector<unsigned int>& modules)
{
  if (m_fineTuned.modules.empty())
    return;
  const auto sameModules = m_fineTuned.modules.findSameModules(modules);
  const auto isChanged = [&](unsigned int module) { return sameModules[module] == ModuleSnapshot::none(); };
  const auto isBesideChanged = [&](InfoNode::edge_iterator_wrapper edges) {
    return std::any_of(edges.begin(), edges.end(), [&](const InfoEdge& e) { return isChanged(e.neighbour->index); });
  };
  EdgeScratch edgeScratch;
  std::vector<bool> toVisit(numLeafNodes());
  for (unsigned int i = 0; i < numLeafNodes(); ++i) {
    InfoNode& leaf = *m_leafNodes[i];
    toVisit[i] = isChanged(modules[i]) || m_fineTuned.isUnsettled[i]
        || isBesideChanged(outEdges(leaf, edgeScratch)) || isBesideChanged(inEdges(leaf, edgeScratch));
  }
  m_optimizer->setNodesToVisit(toVisit);
}

unsigned int InfomapBase::fineTune()
{
  if (depthOfFirstLeaf() != 2)
    throw std::logic_error("InfomapBase::fineTune() called but the tree is not two-level");

  moveLeafNodesToTopModules();

  Log(3).print(" -> moved to codelength {} in {} existing modules. Try tuning...\n", codelengthText(), numActiveModules());

  // Continue to optimize from there to tune leaf nodes
  std::vector<unsigned int> modules(numLeafNodes());
  const auto readModules = [&]() {
    for (unsigned int i = 0; i < numLeafNodes(); ++i)
      modules[i] = m_leafNodes[i]->index;
  };
  readModules();
  leaveOutSettledLeafs(modules);
  unsigned int numEffectiveLoops = optimizeActiveNetwork();
  readModules();
  m_fineTuned.modules.store(std::move(modules));
  m_fineTuned.isUnsettled = m_optimizer->nodesToVisit();
  if (numEffectiveLoops == 0) {
    restoreConsolidatedOptimizationPointIfNoImprovement();
    Log(4) << "Fine-tune didn't improve solution, restoring last.\n";
  } else {
    // Delete existing modules and consolidate fine-tuned modules
    removeTopModulesOfLeafNodes();
    consolidateModules(false);
    checkInvariants(m_root, "fine-tuning");
    Log(4).print("Fine-tune done in {} effective loops to codelength {} in {} modules.\n", numEffectiveLoops, codelengthText(), numTopModules());
  }

  return numEffectiveLoops;
}

unsigned int InfomapBase::findSubModules(InfoNode& module, unsigned int* subModules)
{
  InfomapBase& subInfomap = getCoarseTuneSubInfomap(module)
                                .setTwoLevel(true)
                                .setTuneIterationLimit(1);
  // Free the sub-Infomap on interrupt before unwinding.
  try {
    subInfomap.initNetwork(module).run();
  } catch (const InterruptionError&) {
    module.disposeInfomap();
    throw;
  }

  for (const auto* leaf : subInfomap.leafNodes())
    *subModules++ = leaf->index;
  const unsigned int numSubModules = subInfomap.numTopModules();
  module.disposeInfomap();
  return numSubModules;
}

void InfomapBase::storeSubModules()
{
  for (InfoNode* leaf : m_leafNodes)
    leaf->subModule = InfoNode::noSubModule;
  unsigned int moduleIndexOffset = 0;
  for (const auto& module : m_searchedModules.modules) {
    for (unsigned int k = module.start; k < module.start + module.size; ++k)
      m_leafNodes[m_searchedModules.leaves[k]]->subModule = m_searchedModules.subModules[k] + moduleIndexOffset;
    moduleIndexOffset += module.numSubModules;
  }
}

std::vector<unsigned int> InfomapBase::reuseSubModules(const std::vector<InfoNode*>& modules, SearchedModules& searched)
{
  const auto last = std::move(m_searchedModules);
  m_searchedModules = {};
  std::vector<const SearchedModules::Module*> lastModuleOfLeaf(last.leaves.size(), nullptr);
  for (const auto& module : last.modules) {
    for (unsigned int k = module.start; k < module.start + module.size; ++k)
      lastModuleOfLeaf[last.leaves[k]] = &module;
  }

  const auto findLast = [&](const SearchedModules::Module& module) -> const SearchedModules::Module* {
    // With an engine of the host, a search from the same start can draw other numbers
    if (last.modules.empty() || m_rand.hasCustomEngine())
      return nullptr;
    const auto leaves = searched.leaves.cbegin() + module.start;
    const auto* lastModule = lastModuleOfLeaf[*leaves];
    // A search depends on the leaf nodes, their order and the flow of the module, which is a
    // running sum: another way to the same leaf nodes can have rounded it differently
    if (lastModule->size != module.size || std::memcmp(&lastModule->data, &module.data, sizeof(FlowData)) != 0
        || !std::equal(leaves, leaves + module.size, last.leaves.cbegin() + lastModule->start))
      return nullptr;
    return lastModule;
  };

  std::vector<unsigned int> toSearch;
  for (unsigned int i = 0; i < modules.size(); ++i) {
    auto& module = searched.modules[i];
    // Don't search for sub-modules in too small modules, which are one sub-module of index 0
    if (module.size < 2)
      continue;
    const auto* lastModule = findLast(module);
    if (lastModule == nullptr) {
      toSearch.push_back(i);
      continue;
    }
    module.numSubModules = lastModule->numSubModules;
    const auto lastSubModules = last.subModules.cbegin() + lastModule->start;
    std::copy(lastSubModules, lastSubModules + module.size, searched.subModules.begin() + module.start);
#if INFOMAP_CHECK_INVARIANTS
    std::vector<unsigned int> subModules(module.size);
    if (findSubModules(*modules[i], subModules.data()) != module.numSubModules)
      throw InfomapError(ExitCode::InternalError, "A module searched again has another number of sub-modules than the ones reused");
    if (!std::equal(subModules.cbegin(), subModules.cend(), lastSubModules))
      throw InfomapError(ExitCode::InternalError, "A module searched again has other sub-modules than the ones reused");
#endif
  }
  return toSearch;
}

unsigned int InfomapBase::coarseTune()
{
  if (depthOfFirstLeaf() != 2)
    throw std::logic_error("InfomapBase::coarseTune() called but the tree is not two-level");

  Log(4) << "Coarse-tune...\nPartition each module in sub-modules for coarse tune...\n";

  Log::ScopedMute muteNestedMainRun(isMainInfomap());

  // Search each module on its own, the largest first, shared between threads. A sub-Infomap
  // seeds itself from the config, so what it finds does not depend on the order.
  std::vector<InfoNode*> modules;
  modules.reserve(numTopModules());
  for (auto& module : m_root)
    modules.push_back(&module);

  // The modules as they are now, for this coarse-tuning and the next
  for (unsigned int i = 0; i < numLeafNodes(); ++i)
    m_leafNodes[i]->index = i;
  SearchedModules searched;
  searched.modules.reserve(modules.size());
  unsigned int numLeavesListed = 0;
  for (const auto* module : modules) {
    searched.modules.push_back({ numLeavesListed, module->childDegree(), 1, module->data });
    numLeavesListed += module->childDegree();
  }
  searched.leaves.resize(numLeavesListed);
  listChildIndices(modules, searched.leaves);
  searched.subModules.assign(numLeavesListed, 0);

  // Tuning leaves many modules as they were, and those have the same sub-modules as last time
  auto searchOrder = reuseSubModules(modules, searched);
  std::sort(searchOrder.begin(), searchOrder.end(), [&searched](unsigned int a, unsigned int b) {
    const auto degreeA = searched.modules[a].size;
    const auto degreeB = searched.modules[b].size;
    return degreeA > degreeB || (degreeA == degreeB && a < b);
  });

  std::vector<std::exception_ptr> errors(modules.size());
  const bool isMain = isMainInfomap();
  const int numSearches = static_cast<int>(searchOrder.size());
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 1) if (isMain && !omp_in_parallel())
#endif
  for (int i = 0; i < numSearches; ++i) {
    // No exception may leave the parallel region: the first is rethrown after it.
    const auto moduleIndex = searchOrder[static_cast<std::size_t>(i)];
    try {
      if (interruptRequested())
        continue;
#ifdef _OPENMP
      recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#endif
      Log::ScopedMute muteWorker(isMain);
      auto& module = searched.modules[moduleIndex];
      // The search starts by reading the nodes one after the other along the list of
      // siblings, each from another place in memory. Ask for them all at once instead.
      if (module.size <= maxNodesToPrefetch) {
        const auto* leaves = &searched.leaves[module.start];
        for (unsigned int k = 0; k < module.size; ++k)
          m_leafNodes[leaves[k]]->prefetchAll();
        for (unsigned int k = 0; k < module.size; ++k)
          m_leafNodes[leaves[k]]->prefetchEdges();
      }
      module.numSubModules = findSubModules(*modules[moduleIndex], &searched.subModules[module.start]);
    } catch (...) {
      errors[moduleIndex] = std::current_exception();
    }
  }
  checkCancelled();
  for (const auto& error : errors) {
    if (error)
      std::rethrow_exception(error);
  }

  // Number the sub-modules over all modules
  std::vector<unsigned int> subModules(numLeafNodes());
  unsigned int moduleIndexOffset = 0;
  for (const auto& module : searched.modules) {
    for (unsigned int k = module.start; k < module.start + module.size; ++k)
      subModules[searched.leaves[k]] = searched.subModules[k] + moduleIndexOffset;
    moduleIndexOffset += module.numSubModules;
  }
  m_searchedModules = std::move(searched);

  // Put leaf modules in the calculated sub-modules
  Log(4).print("Move leaf nodes to {} sub-modules... \n", moduleIndexOffset);
  setActiveNetworkFromLeafs();
  initPartitionFrom(subModules);

  Log(4).print("Moved to {} modules...\n", numActiveModules());

  // Replace existing modules but store that structure on the sub-modules
  consolidateModules(true);

  Log(4).print("Consolidated {} sub-modules to codelength {}\n", numTopModules(), codelengthText());

  Log(4) << "Move sub-modules to former modular structure... \n";
  // Put sub-modules in the former modular structure
  std::vector<unsigned int> formerModules(numTopModules());
  std::vector<FlowData> formerModuleFlow;
  formerModuleFlow.reserve(m_searchedModules.modules.size());
  for (const auto& module : m_searchedModules.modules)
    formerModuleFlow.push_back(module.data);
  unsigned int iModule = 0;
  for (auto& subModule : m_root) {
    formerModules[iModule++] = subModule.index;
  }

  setActiveNetworkFromChildrenOfRoot();
  initPartitionFrom(formerModules, formerModuleFlow);

  Log(4).print("Tune sub-modules from codelength {} in {} modules... \n", codelengthText(), numActiveModules());
  const double formerCodelength = getCodelength();
  // Continue to optimize from there to tune sub-modules
  unsigned int numEffectiveLoops = optimizeActiveNetwork();
  Log(4).print("Tuned sub-modules in {} effective loops to codelength {} in {} modules.\n", numEffectiveLoops, codelengthText(), numActiveModules());
  // A loop that doesn't shorten the code has still moved sub-modules, and can lengthen it
  // by more than the loops before it gained.
  if (numEffectiveLoops == 0 || getCodelength() > formerCodelength) {
    numEffectiveLoops = 0;
    initPartitionFrom(formerModules, formerModuleFlow);
    Log(4) << "Coarse-tune didn't improve solution, restoring last.\n";
  }
  consolidateModules(true);
  checkInvariants(m_root, "coarse-tuning");
  Log(4).print("Consolidated tuned sub-modules to codelength {} in {} modules.\n", codelengthText(), numTopModules());
  return numEffectiveLoops;
}

InfomapBase::SuperModuleSearch InfomapBase::searchSuperModules(bool onlyLinkedModules)
{
  SuperModuleSearch search;
  // A module without links to other modules has no flow in or out, and the search groups
  // the modules by that flow. Recorded teleportation moves flow between modules without
  // links, so there every module is searched.
  const bool leaveOutUnlinked = onlyLinkedModules && !recordsTeleportation();
  search.superModules.reserve(numTopModules());
  search.superModuleCodelengths.assign(numTopModules(), 0.0);
  if (leaveOutUnlinked) {
    unsigned int numLinkedModules = 0;
    for (const InfoNode& module : m_root)
      numLinkedModules += module.degree() > 0 ? 1 : 0;
    // Nothing to search: every module stays alone
    if (numLinkedModules < 2) {
      for (unsigned int i = 0; i < numTopModules(); ++i)
        search.superModules.push_back(i);
      search.numSuperModules = numTopModules();
      return search;
    }
  }
  const bool shouldMuteNestedMainRun = isMainInfomap() && !Log::isThreadMuted();
  // Unmutes again if superInfomap.run() throws InterruptionError.
  Log::ScopedSilentRestore restoreSilent(shouldMuteNestedMainRun);
  if (shouldMuteNestedMainRun)
    Log::setSilent(true);
  InfoNode tmp(m_root.data); // Temporary owner for the super Infomap instance
  auto& superInfomap = getSuperInfomap(tmp)
                           .setTwoLevel(true);
  superInfomap.initNetwork(m_root, true, leaveOutUnlinked); //.initSuperNetwork();
  // No interrupt catch needed: local `tmp` owns the super-Infomap, so
  // ~InfoNode frees it if run() throws InterruptionError.
  superInfomap.run();
  restoreSilent.restore();
  search.codelength = superInfomap.getCodelength();
  search.indexCodelength = superInfomap.getIndexCodelength();
  search.numSuperModules = superInfomap.numTopModules();
  // The modules left out each stay alone, numbered after the super modules found
  auto searchedModule = superInfomap.leafNodes().cbegin();
  for (const InfoNode& module : m_root) {
    if (leaveOutUnlinked && module.degree() == 0)
      search.superModules.push_back(search.numSuperModules++);
    else
      search.superModules.push_back((*searchedModule++)->index);
  }
  for (const InfoNode& superModule : superInfomap.root())
    search.superModuleCodelengths[superModule.index] = superModule.codelength;
  return search;
}

// Fine-tuning and coarse-tuning move one node or one sub-module at a time, and the merge
// levels one module at a time. All of them stop where no single move shortens the code,
// also when putting several modules together at once would: pieces of one large sparse
// group each lose by joining a single other piece and gain by all joining. The super-module
// search sees that structure, since it searches the network of modules for an index
// codebook above them. Here its super modules are only candidates: each is priced as one
// module of the two-level code, and kept if that code gets shorter.
unsigned int InfomapBase::mergeSuperModules()
{
  if (depthOfFirstLeaf() != 2)
    throw std::logic_error("InfomapBase::mergeSuperModules() called but the tree is not two-level");

  // Two modules can only merge into one, which the one-level codelength already covers
  const unsigned int numModules = numTopModules();
  if (numModules < 3)
    return 0;

  // A multilevel search starts its super levels from this search if nothing merges here:
  // the modules are then the ones it would search again, with the same result. A two-level
  // search has no super levels, so its search leaves out the modules without links to
  // other modules, which are most of the modules in a network of many small components.
  m_superModuleSearch = searchSuperModules(twoLevel);
  m_haveSuperModuleSearch = !twoLevel;
  const auto& superModules = m_superModuleSearch.superModules;
  const unsigned int numSuperModules = m_superModuleSearch.numSuperModules;
  if (numSuperModules == 1 || numSuperModules == numModules) {
    Console::detail(1, 3, "super-merge: no non-trivial super modules found");
    return 0;
  }

  setActiveNetworkFromChildrenOfRoot();
  initPartition();
  const double codelengthBefore = getCodelength();
  // A multilevel search can instead keep the modules and put the super module above them
  // as a level of the hierarchy, which it tries next. There the merge is only for a super
  // module that codes shorter as one module than as its modules with an index codebook
  // above them: once some super modules are merged, the search for that level may no
  // longer find the others.
  const unsigned int numMerged = mergeActiveNodeGroups(superModules, twoLevel ? nullptr : &m_superModuleSearch.superModuleCodelengths);
  // Tuning starts over after a merge, so the merges together must gain what a tune iteration
  // must gain to count as an improvement. Below that the search ends with the modules it has.
  const bool isImprovement = numMerged > 0 && getCodelength() < codelengthBefore - m_oneLevelCodelength * minimumRelativeTuneIterationImprovement;
  if (!isImprovement) {
    if (numMerged > 0)
      initPartition();
    restoreConsolidatedOptimizationPointIfNoImprovement(true);
    Console::detail(1, 3, "super-merge: no improvement from {} super modules", numSuperModules);
    return 0;
  }
  m_haveSuperModuleSearch = false;

  // Apply the kept merges to a fresh partition, so that the codelength terms carry no
  // rounding from the merges that were tried and undone.
  std::vector<unsigned int> modules(numModules);
  for (unsigned int i = 0; i < numModules; ++i)
    modules[i] = activeNetwork()[i]->index;
  initPartitionFrom(modules);
  consolidateModules(true);
  checkInvariants(m_root, "merging super modules");
  m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
  Console::detail(1, 3, "super-merge: merged the modules of {} super modules {} codelength {}, {} modules", numMerged, Console::arrow(), codelengthText(), numTopModules());
  return numMerged;
}

unsigned int InfomapBase::calculateNumNonTrivialTopModules() const
{
  if (root().childDegree() == 1)
    return 0;
  unsigned int numNonTrivialTopModules = 0;
  for (auto& module : m_root) {
    if (module.childDegree() > 1)
      ++numNonTrivialTopModules;
  }
  return numNonTrivialTopModules;
}

unsigned int InfomapBase::calculateMaxDepth() const
{
  unsigned int maxDepth = 0;
  for (auto it(m_root.begin_tree()); !it.isEnd(); ++it) {
    if (it->isLeaf()) {
      maxDepth = std::max(maxDepth, it.depth());
    }
  }
  return maxDepth;
}

unsigned int InfomapBase::findHierarchicalSuperModules(unsigned int superLevelLimit)
{
  if (superLevelLimit == 0)
    return 0;

  unsigned int numLevelsCreated = 0;
  double oldIndexLength = getIndexCodelength();
  double hierarchicalCodelength = getCodelength();
  double workingHierarchicalCodelength = hierarchicalCodelength;

  const unsigned int prefBaseDepth = depthOfFirstLeaf(); // #308: depth before super levels are added

  if (!haveModules())
    throw std::logic_error("Trying to find hierarchical super modules without any modules");

  std::vector<std::string> prettyCompression;
  auto progress = Console().progress("Super-level");
  progress.update("working…");

  // Add index codebooks as long as the code gets shorter
  do {
    Console::detail(1, "super iter {}: searching {} modules", numLevelsCreated + 1, numTopModules());
    // The two-level search has done this search already if it ended on merging no super modules
    const bool haveSearch = m_haveSuperModuleSearch && m_superModuleSearch.superModules.size() == numTopModules();
    const SuperModuleSearch search = haveSearch ? std::move(m_superModuleSearch) : searchSuperModules();
    m_haveSuperModuleSearch = false;
    double superCodelength = search.codelength;
    double superIndexCodelength = search.indexCodelength;

    unsigned int numSuperModules = search.numSuperModules;
    bool trivialSolution = numSuperModules == 1 || numSuperModules == numTopModules();

    if (trivialSolution) {
      Console::detail(1, "super: no non-trivial super modules found");
      break;
    }

    // #308: bias the super-level accept test by the depth it would create.
    const double superPrefBias = twoLevel
        ? 0.0
        : prefLevelsBias(preferredNumberOfLevels, preferredNumberOfLevelsStrength, prefBaseDepth + numLevelsCreated + 1);
    bool improvedCodelength = superCodelength < oldIndexLength - minimumCodelengthImprovement + superPrefBias;
    if (!improvedCodelength) {
      Console::detail(1, "super: index codebook not improved over one-level");
      break;
    }

    workingHierarchicalCodelength += superCodelength - oldIndexLength;

    const double superCompression = hierarchicalCodelength < 1e-16 ? 0.0 : (hierarchicalCodelength - workingHierarchicalCodelength) / hierarchicalCodelength * 100;
    prettyCompression.push_back(logPercent(superCompression));
    if (isLogVisible())
      progress.update(fmt::format(FMT_STRING("working… codelength {} · {} top modules"), logText(workingHierarchicalCodelength), numSuperModules));
    Console::detail(1, "super iter {}: found {} super modules, codelength {:g} + {:g} + {:g} = {:g}", numLevelsCreated + 1, numSuperModules, superIndexCodelength, superCodelength - superIndexCodelength, workingHierarchicalCodelength - superCodelength, workingHierarchicalCodelength);

    // Merge current top modules to two-level solution found in the super Infomap instance.
    setActiveNetworkFromChildrenOfRoot();
    initPartitionFrom(search.superModules);

    // Consolidate the dynamic modules without replacing any existing ones.
    consolidateModules(false);

    // The arrow has to land on an index codelength, since that is what the sentence
    // says and what oldIndexLength is updated to just below. It used to print
    // io::stringify(*this): a correctly computed but different quantity -- the whole
    // objective over the module network after the flat initPartition above -- so the
    // line compared an index codelength against a full one and reported a value
    // larger than the codelength the very next line announces (#837).
    Console::detail(1, "super: consolidated {} modules, index codelength {:g} {} {:g}", numTopModules(), oldIndexLength, Console::arrow(), superIndexCodelength);

    hierarchicalCodelength = workingHierarchicalCodelength;
    oldIndexLength = superIndexCodelength;

    ++numLevelsCreated;

    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

  } while (m_numNonTrivialTopModules > 1 && numLevelsCreated != superLevelLimit);

  // Restore the temporary transformation of flow to enter flow on super modules
  resetFlowOnModules();

  if (isLogVisible())
    progress.finish(fmt::format(FMT_STRING("{} {} codelength {}, {} top modules"), compressionSummary(prettyCompression), Console::arrow(), logText(hierarchicalCodelength), numTopModules()));
  Console::detail(1, "super-level: added {} levels, codelength {}", numLevelsCreated, logText(hierarchicalCodelength));

  // Calculate and store hierarchical codelengths
  m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
  checkInvariants(m_root, "the super-module search");

  return numLevelsCreated;
}

unsigned int InfomapBase::findHierarchicalSuperModulesFast(unsigned int superLevelLimit)
{
  if (superLevelLimit == 0)
    return 0;

  unsigned int numLevelsCreated = 0;
  double oldIndexLength = getIndexCodelength();
  double hierarchicalCodelength = getCodelength();
  double workingHierarchicalCodelength = hierarchicalCodelength;

  Log(1) << "\nFind hierarchical super modules iteratively...\n";
  Log(1) << "Fast super-level compression: " << std::setprecision(2) << std::flush;

  // Add index codebooks as long as the code gets shorter
  do {
    Log(1).print("Iteration {}, finding super modules fast to {}{}... \n", numLevelsCreated + 1, numTopModules(), haveModules() ? " modules" : " nodes");

    if (haveModules()) {
      setActiveNetworkFromChildrenOfRoot();
      transformNodeFlowToEnterFlow(m_root);
      initSuperNetwork();
    } else {
      setActiveNetworkFromLeafs();
    }

    initPartition();

    unsigned int numEffectiveLoops = optimizeActiveNetwork();

    double codelength = getCodelength();
    double indexCodelength = getIndexCodelength();
    unsigned int numSuperModules = numActiveModules();
    bool trivialSolution = numSuperModules == 1 || numSuperModules == activeNetwork().size();

    bool acceptSolution = !trivialSolution && codelength < oldIndexLength - minimumCodelengthImprovement;
    // Force at least one modular level!
    bool acceptByForce = !acceptSolution && !haveModules();
    if (acceptByForce)
      acceptSolution = true;

    workingHierarchicalCodelength += codelength - oldIndexLength;

    Log(1) << hideIf(!acceptSolution) << (hierarchicalCodelength < 1e-16 ? 0.0 : (hierarchicalCodelength - workingHierarchicalCodelength) / hierarchicalCodelength * 100) << "% " << std::flush;
    Console::note(1, "Found {} super modules in {} effective loops with hierarchical codelength {:g} + {:g} = {:g}{}", numActiveModules(), numEffectiveLoops, indexCodelength, workingHierarchicalCodelength - indexCodelength, workingHierarchicalCodelength, acceptSolution ? "" : ", discarding the solution.");
    Log(1) << std::flush;
    Log(1).print("{:g} -> {}\n", oldIndexLength, codelengthText());

    if (!acceptSolution) {
      restoreConsolidatedOptimizationPointIfNoImprovement(true);
      break;
    }

    // Consolidate the dynamic modules without replacing any existing ones.
    consolidateModules(false);

    hierarchicalCodelength = workingHierarchicalCodelength;
    oldIndexLength = indexCodelength;

    ++numLevelsCreated;

    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

  } while (m_numNonTrivialTopModules > 1 && numLevelsCreated != superLevelLimit);

  // Restore the temporary transformation of flow to enter flow on super modules
  resetFlowOnModules();

  Log(1).print("to codelength {} in {} top modules.\n", logText(hierarchicalCodelength), numTopModules());
  Log(1).print("Finding super modules done! Added {} levels with hierarchical codelength {} in {} top modules.\n", numLevelsCreated, logText(hierarchicalCodelength), numTopModules());

  // Calculate and store hierarchical codelengths
  m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
  checkInvariants(m_root, "the super-module search");

  return numLevelsCreated;
}

void InfomapBase::transformNodeFlowToEnterFlow(InfoNode& parent)
{
  double sumFlow = 0.0;
  for (auto& module : m_root) {
    module.data.flow = module.data.enterFlow;
    sumFlow += module.data.flow;
  }
  parent.data.flow = sumFlow;
}

void InfomapBase::resetFlowOnModules()
{
  // Reset flow on all modules
  for (auto& module : m_root.infomapTree()) {
    if (!module.isLeaf())
      module.data.flow = 0.0;
  }
  // Aggregate flow from leaf nodes up in the tree
  for (InfoNode* n : m_leafNodes) {
    double leafNodeFlow = n->data.flow;
    InfoNode* module = n->parent;
    do {
      module->data.flow += leafNodeFlow;
      module = module->parent;
    } while (module != nullptr);
  }
}

unsigned int InfomapBase::removeModules()
{
  // Flatten until every child of root is a leaf. This used to loop on numLevels(),
  // which then followed the firstChild chain only (what depthOfFirstLeaf does now), so
  // it under-counted a ragged multilevel tree and stopped early, leaving deeper module
  // subtrees behind. Loop on "any non-leaf child" instead so ragged trees (e.g. from
  // materialize-and-free) flatten completely. For the uniform trees produced elsewhere
  // this does the same number of passes as before.
  auto rootHasModuleChild = [this]() {
    for (auto& child : m_root)
      if (!child.isLeaf())
        return true;
    return false;
  };

  unsigned int numLevelsDeleted = 0;
  while (rootHasModuleChild()) {
    m_root.replaceChildrenWithGrandChildren();
    ++numLevelsDeleted;
  }
  if (numLevelsDeleted > 0) {
    Console::detail(2, "removed {} levels of modules", numLevelsDeleted);
  }
  return numLevelsDeleted;
}

unsigned int InfomapBase::removeSubModules(bool recalculateCodelengthOnTree)
{
  // Loop on "any top module still has a module child" for the reason removeModules
  // gives above: the old numLevels() followed the firstChild chain only, so on a ragged
  // tree it reported the leftmost branch's depth and this loop stopped while deeper
  // branches were still nested. What came out was neither the two-level tree the caller
  // asked for nor a codelength of it -- calcCodelengthOnTree below then scored a tree
  // that still had sub-modules in it (#898).
  auto anyModuleHasModuleChild = [this]() {
    for (auto& module : m_root)
      for (auto& child : module)
        if (!child.isLeaf())
          return true;
    return false;
  };

  unsigned int numLevelsDeleted = 0;
  while (anyModuleHasModuleChild()) {
    for (InfoNode& module : m_root)
      module.replaceChildrenWithGrandChildren();
    ++numLevelsDeleted;
  }
  if (numLevelsDeleted > 0) {
    Console::detail(2, "removed {} levels of sub-modules", numLevelsDeleted);
    if (recalculateCodelengthOnTree)
      calcCodelengthOnTree(root(), false);
  }
  return numLevelsDeleted;
}

// Sub-modules with fewer children than this are partitioned inline by the
// task that found them instead of as their own task, keeping the task count
// proportional to the work that can actually run in parallel.
constexpr unsigned int minChildDegreeForPartitionTask = 16;

namespace detail {
  // Per-module result of the recursive partitioning task graph. Children are
  // sized once before their tasks are spawned, so each task writes only its
  // own record through a stable address.
  struct PartitionTaskRecord {
    double indexCodelength = 0.0;
    double moduleCodelength = 0.0;
    double leafCodelength = 0.0;
    double queueFlow = 0.0; // flow of the sub-queue spawned from this module
    std::vector<PartitionTaskRecord> children;
    // An error from this module's task. It must not escape the OpenMP task, so it is
    // kept here and rethrown once the task graph has joined.
    std::exception_ptr error;
  };

  inline void rethrowFirstError(const std::vector<PartitionTaskRecord>& records)
  {
    for (const auto& record : records) {
      if (record.error)
        std::rethrow_exception(record.error);
      rethrowFirstError(record.children);
    }
  }
} // namespace detail

unsigned int InfomapBase::recursivePartition()
{
  double indexCodelength = getIndexCodelength();
  double hierarchicalCodelength = m_hierarchicalCodelength;

  std::vector<std::string> prettyCompression;
  auto progress = Console().progress("Recursive");
  progress.update("working…");

  PartitionQueue partitionQueue;
  std::string queueSource;
  if (fastHierarchicalSolution > 0) {
    queueLeafModules(partitionQueue);
    // partitionQueue.level, not a depth recomputed here (#1036): queueLeafModules already
    // recorded the depth of the deepest queued module. The old `numLevels() - 2` walked the
    // first-child chain, and its - 2 named the level above the modules it describes.
    queueSource = fmt::format(FMT_STRING("{} sub modules on level {}"), partitionQueue.size(), partitionQueue.level);
  } else {
    queueTopModules(partitionQueue);
    queueSource = fmt::format(FMT_STRING("{} top modules"), partitionQueue.size());
    double moduleCodelength = 0.0;
    for (auto& module : m_root)
      moduleCodelength += module.codelength;
    // The tree-level term, as calcCodelengthOnTree adds it: no node holds it, and
    // without it a tree with K != K_pref top modules was reported |K - K_pref| short.
    hierarchicalCodelength = indexCodelength + moduleCodelength + calcTreeCodelengthCost(numTopModules());
  }
  Console::detail(1, "recursive: from {}, codelength {:g} + {:g} = {}", queueSource, indexCodelength, hierarchicalCodelength - indexCodelength, logText(hierarchicalCodelength));

  double sumConsolidatedCodelength = hierarchicalCodelength - partitionQueue.moduleCodelength;

  const bool shouldMuteNestedMainRun = isMainInfomap() && !Log::isThreadMuted();
  bool isSilent = false;
  if (shouldMuteNestedMainRun) {
    isSilent = Log::isSilent();
  }

  // Run the whole recursion as a task graph: every module is one task that
  // spawns tasks for its accepted sub-modules, so threads flow from finished
  // branches into deeper levels instead of waiting at per-level barriers.
  // Each sub-Infomap re-seeds from the config seed, so per-module results are
  // independent of execution order. Per-module statistics are recorded and
  // aggregated afterwards in the same order as the former level-synchronous
  // queue, reproducing its codelengths and log output exactly.
  const unsigned int startLevel = partitionQueue.level;
  std::vector<detail::PartitionTaskRecord> rootRecords(partitionQueue.size());

  if (shouldMuteNestedMainRun)
    Log::setSilent(true);

  {
    // Spawn the largest modules first so the dominant subtrees start immediately
    std::vector<PartitionQueue::size_t> spawnOrder(partitionQueue.size());
    std::iota(spawnOrder.begin(), spawnOrder.end(), PartitionQueue::size_t { 0 });
    std::sort(spawnOrder.begin(), spawnOrder.end(), [&partitionQueue](PartitionQueue::size_t a, PartitionQueue::size_t b) {
      return partitionQueue[a]->data.flow > partitionQueue[b]->data.flow;
    });

#ifdef _OPENMP
#pragma omp parallel
#pragma omp single
#endif
    {
#ifdef _OPENMP
      recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#endif
      for (auto moduleIndex : spawnOrder) {
        // Stop spawning once cancelled; never throw inside the task region (#412).
        if (interruptRequested())
          break;
        InfoNode* module = partitionQueue[moduleIndex];
        detail::PartitionTaskRecord* record = &rootRecords[moduleIndex];
#ifdef _OPENMP
#pragma omp task firstprivate(module, record)
#endif
        partitionModuleRecursively(*module, startLevel, *record);
      }
#ifdef _OPENMP
#pragma omp taskwait
#endif
    }
  }

  if (shouldMuteNestedMainRun)
    Log::setSilent(isSilent);

  // Tasks have joined: throwing here is safe (outside any OpenMP block) and
  // aborts the recursion if a sub-run failed or a cancel was requested while tasks ran (#412).
  detail::rethrowFirstError(rootRecords);
  checkCancelled();

  // Aggregate the recorded statistics level by level, visiting the records in
  // the same order as the former level-synchronous queue concatenated them, so
  // all floating-point sums and printed values match it exactly.
  std::vector<const detail::PartitionTaskRecord*> levelRecords;
  levelRecords.reserve(rootRecords.size());
  for (auto& record : rootRecords)
    levelRecords.push_back(&record);

  unsigned int level = startLevel;
  double queueFlow = partitionQueue.flow;
  while (!levelRecords.empty()) {
    const auto levelNum = level;
    const auto levelFlowPct = queueFlow * 100;
    const auto levelModules = levelRecords.size();

    double sumIndexCodelength = 0.0;
    double sumModuleCodelengths = 0.0;
    double sumLeafCodelength = 0.0;
    std::vector<const detail::PartitionTaskRecord*> nextLevelRecords;
    double nextQueueFlow = 0.0;
    for (const auto* record : levelRecords) {
      sumIndexCodelength += record->indexCodelength;
      sumModuleCodelengths += record->moduleCodelength;
      sumLeafCodelength += record->leafCodelength;
      if (!record->children.empty()) {
        nextQueueFlow += record->queueFlow;
        for (const auto& child : record->children)
          nextLevelRecords.push_back(&child);
      }
    }

    double leftToImprove = sumModuleCodelengths;
    sumConsolidatedCodelength += sumIndexCodelength + sumLeafCodelength;
    double limitCodelength = sumConsolidatedCodelength + leftToImprove;

    const double recursiveCompression = hierarchicalCodelength < 1e-16 ? 0.0 : (hierarchicalCodelength - limitCodelength) / hierarchicalCodelength * 100;
    prettyCompression.push_back(logPercent(recursiveCompression));
    if (isLogVisible())
      progress.update(fmt::format(FMT_STRING("working… {} levels · codelength {}"), levelNum, logText(limitCodelength)));
    Console::detail(1, "level {}: {} modules ({:g}% flow) {} codelength {:.6g} + {:.6g} (+{:.6g} to improve) = {} bits", levelNum, levelModules, levelFlowPct, Console::arrow(), sumIndexCodelength, sumLeafCodelength, leftToImprove, logText(limitCodelength));

    hierarchicalCodelength = limitCodelength;

    levelRecords = std::move(nextLevelRecords);
    queueFlow = nextQueueFlow;
    ++level;
  }

  // Store resulting hierarchical codelength
  m_hierarchicalCodelength = hierarchicalCodelength;
  checkInvariants(m_root, "the recursive search");

  if (isLogVisible())
    progress.finish(fmt::format(FMT_STRING("{} {} {} levels, codelength {}"), compressionSummary(prettyCompression), Console::arrow(), level, logText(hierarchicalCodelength)));

  return level;
}

// Every level in the tree was accepted by one of two tests, and neither asks whether
// a module still earns its codebook once its children exist. findHierarchicalSuperModules
// accepts a super level as a whole -- its super modules stand or fall together -- and
// partitionModuleRecursively accepts a module's sub-partition against that module
// flat, which is sound but leaves the level it sits in unexamined. Nothing compares
// p -> m -> {c} with p -> {c, siblings}. On ninetriangles the super level saves 0.13 bits
// and is rightly kept, while dissolving any one of its three identical super modules
// saves 0.014 bits -- and only one may go, since after the first the other two stop
// paying (#1074). Hence best-first: the gains interact along sibling and ancestor
// chains, and creation order banks a sixth of the gain on science2001.
//
// Runs after the recursion has joined rather than inside its tasks: dissolving m does
// not change what the recursion finds below it, the task graph relies on per-module
// independence, and the depth-1 candidates come from the super-level build anyway.
unsigned int InfomapBase::dissolveUnprofitableModules()
{
  // Both biases charge tree-level costs -- |K - K_pref| on the number of top modules,
  // the depth bias per level created -- that a local gain cannot see. A depth
  // preference with zero strength is a no-op everywhere else and has to be one here.
  const bool depthBiasActive = preferredNumberOfLevels > 0 && preferredNumberOfLevelsStrength > 0.0;
  if (preferredNumberOfModules > 0 || depthBiasActive)
    return 0;

  // Lifting a module's children into its parent must not put leaves beside modules
  // there, so only a module of modules qualifies -- unless it is the parent's only
  // child, in which case the parent simply becomes a leaf module.
  auto isCandidate = [](const InfoNode& m) {
    return !m.isRoot() && !m.isLeaf() && (!m.firstChild->isLeaf() || m.parent->childDegree() == 1);
  };

  // The parent's term with m's children in m's place, priced by the objective on the
  // spliced tree so composed objectives are exact; m's own term disappears.
  auto dissolveGain = [this](InfoNode& m) {
    InfoNode& parent = *m.parent;
    const double before = parent.codelength + m.codelength;
    m.liftChildrenIntoParent();
    const double after = calcCodelength(parent);
    m.restoreLiftedChildren();
    return before - after;
  };

  // Pricing the parent reads all its children, which for the modules under a root with
  // very many of them is quadratic. Most of them do not pay to dissolve, and that shows
  // from the module's own children: the index codebook of the parent changes only by the
  // use of its codewords, whichever the objective is. The entropy correction, left out
  // here, adds to the cost of the codewords lifted. So this is never below the gain, save
  // for rounding.
  std::unordered_map<const InfoNode*, double> codewordUse;
  auto calcCodewordUse = [](const InfoNode& parent) {
    double use = parent.data.exitFlow;
    for (const auto& child : parent)
      use += child.data.enterFlow;
    return use;
  };
  auto upperBoundOfGain = [&](const InfoNode& m) {
    const InfoNode& parent = *m.parent;
    auto known = codewordUse.find(&parent);
    if (known == codewordUse.end())
      known = codewordUse.emplace(&parent, calcCodewordUse(parent)).first;
    const double useBefore = known->second;
    double useAfter = useBefore - m.data.enterFlow;
    double sumEnterLogEnter = 0.0;
    for (const auto& child : m) {
      useAfter += child.data.enterFlow;
      sumEnterLogEnter += infomath::plogp(child.data.enterFlow);
    }
    const double parentDelta = infomath::plogp(useAfter) - infomath::plogp(useBefore) + infomath::plogp(m.data.enterFlow) - sumEnterLogEnter;
    return m.codelength - parentDelta;
  };
  // Has to be smaller than minimumCodelengthImprovement (1e-10 by default). Many modules
  // gain nothing at all, and with a larger margin each of them reads the whole parent.
  constexpr double roundingMargin = 5e-11;

  struct Candidate {
    double gain;
    unsigned int order; // ties go to the earlier offer, so the result is deterministic
    unsigned int version;
    InfoNode* node;
    bool operator<(const Candidate& other) const noexcept
    {
      return gain < other.gain || (gain == other.gain && order > other.order);
    }
  };
  std::priority_queue<Candidate> queue;
  // A node's live entry is the one carrying its current version; older entries are
  // skipped when popped. Erased once the node is destroyed, and nothing allocates an
  // InfoNode during the pass, so a dead pointer can never denote a live node.
  std::unordered_map<InfoNode*, unsigned int> versions;
  unsigned int nextOrder = 0;
  auto offer = [&](InfoNode& m) {
    const unsigned int version = ++versions[&m];
    if (!isCandidate(m))
      return;
    if (!m.firstChild->isLeaf() && upperBoundOfGain(m) < minimumCodelengthImprovement - roundingMargin) {
#if INFOMAP_CHECK_INVARIANTS
      const double skippedGain = dissolveGain(m);
      if (skippedGain > minimumCodelengthImprovement)
        throw std::logic_error("InfomapBase::dissolveUnprofitableModules(): the bound leaves out a module that pays to dissolve");
#endif
      return;
    }
    const double gain = dissolveGain(m);
    if (gain > minimumCodelengthImprovement)
      queue.push({ gain, nextOrder++, version, &m });
  };

  // Every module term current, root included: the gains read node.codelength.
  // This is calcCodelengthOnTree(), which would read the whole tree once more.
  double codelengthBefore = 0.0;
  std::vector<InfoNode*> modules;
  for (auto& node : m_root.infomapTree()) {
    if (node.isLeaf())
      continue;
    node.codelength = calcCodelength(node);
    codelengthBefore += node.codelength;
    if (!node.isRoot())
      modules.push_back(&node);
  }
  codelengthBefore += calcTreeCodelengthCost(m_root.childDegree());
  // Collected first: offer() splices the chain the tree iterator is walking.
  for (InfoNode* module : modules)
    offer(*module);

  unsigned int numDissolved = 0;
  while (!queue.empty()) {
    const Candidate top = queue.top();
    queue.pop();
    auto live = versions.find(top.node);
    if (live == versions.end() || live->second != top.version)
      continue;
    InfoNode& parent = *top.node->parent;
    top.node->liftChildrenIntoParent();
    top.node->destroyLifted();
    versions.erase(live);
    codewordUse.erase(top.node);
    codewordUse[&parent] = calcCodewordUse(parent);
    parent.codelength = calcCodelength(parent);
    ++numDissolved;

    // The parent's gain reads its new child set; its children's gains read its new term.
    offer(parent);
    std::vector<InfoNode*> children;
    for (auto& child : parent) {
      if (!child.isLeaf())
        children.push_back(&child);
    }
    for (InfoNode* child : children)
      offer(*child);
  }

  if (numDissolved > 0) {
    m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
    // A dissolved top module lifts its children to the top level (#1361).
    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
    Console::detail(1, "prune: dissolved {} modules, codelength {} {} {}", numDissolved, logText(codelengthBefore), Console::arrow(), logText(m_hierarchicalCodelength));
  }
  return numDissolved;
}

// The accept test of partitionModuleRecursively, run on a finished tree: does a
// module's sub-tree code better than the module as one leaf module? Flattening a
// module keeps its flow, enter and exit flow, so only its own term and the terms
// below it change, and the number of top modules stays, so --preferred-number-of-
// modules prices both trees alike. The dissolve pass cannot do this: it lifts one
// module of modules at a time, never a module of leaf modules into its parent.
unsigned int InfomapBase::flattenUnprofitableModules()
{
  // The depth bias keeps levels on purpose without pricing them in the codelength.
  const bool depthBiasActive = preferredNumberOfLevels > 0 && preferredNumberOfLevelsStrength > 0.0;
  if (depthBiasActive)
    return 0;

  // Every module term current: the sub-tree sums read node.codelength.
  const double codelengthBefore = calcCodelengthOnTree(root(), true);

  // Reverse pre-order puts every module after its descendants, so a module is judged
  // on its flattened children, and flattening it only destroys modules already visited.
  std::vector<InfoNode*> modules;
  for (auto& node : m_root.infomapTree()) {
    if (!node.isLeaf() && !node.isRoot())
      modules.push_back(&node);
  }

  unsigned int numFlattened = 0;
  std::vector<InfoNode*> below;
  for (auto moduleIt = modules.rbegin(); moduleIt != modules.rend(); ++moduleIt) {
    InfoNode& module = **moduleIt;
    if (module.isLeafModule())
      continue;

    double subTreeCodelength = 0.0;
    below.clear();
    for (auto& node : module.infomapTree()) {
      if (node.isLeaf())
        continue;
      subTreeCodelength += node.codelength;
      if (&node != &module)
        below.push_back(&node);
    }

    // Lift the deepest first and restore in the opposite order: each lift and its
    // restore then see the same chain.
    for (auto it = below.rbegin(); it != below.rend(); ++it)
      (*it)->liftChildrenIntoParent();
    const double flatCodelength = calcCodelength(module);

    if (flatCodelength < subTreeCodelength - minimumCodelengthImprovement) {
      for (InfoNode* node : below)
        node->destroyLifted();
      module.codelength = flatCodelength;
      ++numFlattened;
    } else {
      for (InfoNode* node : below)
        node->restoreLiftedChildren();
    }
  }

  if (numFlattened > 0) {
    m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
    Console::detail(1, "prune: flattened {} modules, codelength {} {} {}", numFlattened, logText(codelengthBefore), Console::arrow(), logText(m_hierarchicalCodelength));
  }
  return numFlattened;
}

void InfomapBase::queueTopModules(PartitionQueue& partitionQueue)
{
  // Add modules to partition queue
  unsigned int numNonTrivialModules = 0;
  partitionQueue.resize(numTopModules());
  double sumFlow = 0.0;
  double sumNonTrivialFlow = 0.0;
  double sumModuleCodelength = 0.0;
  unsigned int moduleIndex = 0;
  for (auto& module : m_root) {
    partitionQueue[moduleIndex] = &module;
    sumFlow += module.data.flow;
    sumModuleCodelength += module.codelength;
    if (module.childDegree() > 1) {
      ++numNonTrivialModules;
      sumNonTrivialFlow += module.data.flow;
    }
    ++moduleIndex;
  }
  partitionQueue.flow = sumFlow;
  partitionQueue.numNonTrivialModules = numNonTrivialModules;
  partitionQueue.nonTrivialFlow = sumNonTrivialFlow;
  partitionQueue.indexCodelength = getIndexCodelength();
  partitionQueue.moduleCodelength = sumModuleCodelength;
  partitionQueue.level = 1;
}

void InfomapBase::queueLeafModules(PartitionQueue& partitionQueue)
{
  unsigned int numLeafModules = 0;
  for (auto& node : m_root.infomapTree()) {
    if (node.isLeafModule())
      ++numLeafModules;
  }

  // Add modules to partition queue
  partitionQueue.resize(numLeafModules);
  unsigned int numNonTrivialModules = 0;
  double sumFlow = 0.0;
  double sumNonTrivialFlow = 0.0;
  double sumModuleCodelength = 0.0;
  unsigned int moduleIndex = 0;
  unsigned int maxDepth = 0;
  for (auto it = m_root.begin_tree(); !it.isEnd(); ++it) {
    if (it->isLeafModule()) {
      auto& module = *it;
      partitionQueue[moduleIndex] = it.current();
      sumFlow += module.data.flow;
      sumModuleCodelength += module.codelength;
      if (module.childDegree() > 1) {
        ++numNonTrivialModules;
        sumNonTrivialFlow += module.data.flow;
      }
      maxDepth = std::max(maxDepth, it.depth());
      ++moduleIndex;
    }
  }
  partitionQueue.flow = sumFlow;
  partitionQueue.numNonTrivialModules = numNonTrivialModules;
  partitionQueue.nonTrivialFlow = sumNonTrivialFlow;
  partitionQueue.indexCodelength = getIndexCodelength();
  partitionQueue.moduleCodelength = sumModuleCodelength;
  partitionQueue.level = maxDepth;
}

void InfomapBase::partitionModuleRecursively(InfoNode& module, unsigned int level, detail::PartitionTaskRecord& record) const noexcept
{
  // Runs as an OpenMP task, which no exception may leave: keep it on the record,
  // recursivePartition rethrows it once the task graph has joined.
  try {
    partitionModule(module, level, record);
  } catch (...) {
    record.error = std::current_exception();
  }
}

void InfomapBase::partitionModule(InfoNode& module, unsigned int level, detail::PartitionTaskRecord& record) const
{
  module.codelength = calcCodelength(module);
  // Delete former sub-structure if exists
  if (module.disposeInfomap())
    module.codelength = calcCodelength(module);

  // Inside an OpenMP task: bail without throwing; recursivePartition throws once
  // after the region (#412).
  if (interruptRequested()) {
    record.leafCodelength = module.codelength;
    return;
  }

  // If only trivial substructure is to be found, no need to create infomap instance to find sub-module structures.
  if (module.childDegree() <= 2) {
    record.leafCodelength = module.codelength;
    return;
  }

  // The last coarse-tuning searched these nodes on their own too, and kept them together
  const unsigned int firstSubModule = module.firstChild->subModule;
  if (firstSubModule != InfoNode::noSubModule
      && std::all_of(module.begin_child(), module.end_child(), [firstSubModule](const InfoNode& child) { return child.subModule == firstSubModule; })) {
    record.leafCodelength = module.codelength;
    return;
  }

  double oldModuleCodelength = module.codelength;

  faultinjection::inject(faultinjection::Site::RecursiveSubNetwork);
  auto& subInfomap = getSubInfomap(module)
                         .initNetwork(module);
  // Run two-level partition + find hierarchically super modules (skip recursion).
  // Contain an interrupt from the sub-run so it can't escape the enclosing
  // OpenMP task; free the sub-Infomap and bail (the flag stays set) (#412).
  try {
    subInfomap.setOnlySuperModules(true).run();
  } catch (const InterruptionError&) {
    module.disposeInfomap();
    module.codelength = oldModuleCodelength;
    record.leafCodelength = module.codelength;
    return;
  } catch (const std::exception&) {
    module.disposeInfomap();
    module.codelength = oldModuleCodelength;
    record.leafCodelength = module.codelength;
    record.error = std::current_exception();
    return;
  }

  double subCodelength = subInfomap.getHierarchicalCodelength();
  double subIndexCodelength = subInfomap.root().codelength;
  double subModuleCodelength = subCodelength - subIndexCodelength;
  InfoNode& subRoot = *module.getInfomapRoot();
  unsigned int numSubModules = subRoot.childDegree();
  bool trivialSubPartition = numSubModules == 1 || numSubModules == module.childDegree();
  // #308: bias the refinement accept test by the local recursion depth (level + 1).
  const double subPrefBias = twoLevel
      ? 0.0
      : prefLevelsBias(preferredNumberOfLevels, preferredNumberOfLevelsStrength, level + 1);
  bool improvedCodelength = subCodelength < oldModuleCodelength - minimumCodelengthImprovement + subPrefBias;

  if (trivialSubPartition || !improvedCodelength) {
    Console::detail(1, "disposing unaccepted sub Infomap instance");
    module.disposeInfomap();
    module.codelength = oldModuleCodelength;
    record.leafCodelength = module.codelength;
    return;
  }

  // Improvement
  PartitionQueue subQueue;
  subInfomap.queueTopModules(subQueue);
  record.moduleCodelength = subModuleCodelength;
  record.queueFlow = subQueue.flow;

  const auto numSubModulesQueued = subQueue.size();
  // Sized once before spawning so child records have stable addresses
  record.children.resize(numSubModulesQueued);

  // Materialize this sub-partition into real children of `module`, then dispose
  // the sub-Infomap so its working set (cloned active network + pools + maps) is
  // freed immediately instead of being held live until the whole recursion ends.
  // Top-down: `module`'s children are original main-tree leaves, so the new
  // sub-module nodes reparent originals (never clones-of-clones). NOTE: this does
  // NOT guarantee byte-identical output — recursing on original leaves sees a
  // different edge order than the lazy clone path, so the order-sensitive greedy
  // optimizer can settle on a different (quality-equivalent) optimum on deep
  // networks; output is byte-identical only where recursion stays shallow.
  // New module nodes are heap-allocated (NOT the instance pool): the
  // task graph runs this function concurrently and ObjectPool is per-instance,
  // not thread-safe; malloc is. They are few, and InfoNode teardown deletes
  // non-pool nodes via `delete`. Until they are attached they are owned here, and
  // everything that can throw runs before `module` lets go of its leaves, so a
  // failure leaves the tree as it was and frees what was built (#1252).
  std::vector<InfoNode*> materializedSubModules(numSubModulesQueued, nullptr);
  {
    std::vector<std::unique_ptr<InfoNode>> ownedSubModules;
    ownedSubModules.reserve(numSubModulesQueued);
    for (unsigned int k = 0; k < numSubModulesQueued; ++k) {
      InfoNode* cloneSubModule = subQueue[k];
      cloneSubModule->index = k; // To find the new node from the old, which is about to go
      ownedSubModules.push_back(std::make_unique<InfoNode>(cloneSubModule->data));
      InfoNode* newSubModule = ownedSubModules.back().get();
      newSubModule->codelength = cloneSubModule->codelength;
      // So the materialized node is equivalent to the lazy sub-Infomap module node.
      copyModuleAggregates(*newSubModule, *cloneSubModule);
      materializedSubModules[k] = newSubModule;
    }

    std::vector<InfoNode*> originalLeaves;
    originalLeaves.reserve(module.childDegree());
    for (auto& child : module)
      originalLeaves.push_back(&child);

    // The sub-Infomap clones `module`'s leaves 1:1 in the same order, so clone
    // leaf i corresponds to original leaf i. Assert that invariant explicitly:
    // an indexed loop with a size check fails fast with a clear error if future
    // subnetwork-generation changes ever break it, instead of walking the clone
    // iterator past end() (UB / SIGSEGV).
    const auto& cloneLeaves = subInfomap.leafNodes();
    if (cloneLeaves.size() != originalLeaves.size())
      throw std::logic_error("InfomapBase::partitionModuleRecursively(): sub-Infomap leaf count does not match the module's original leaves");
    std::vector<InfoNode*> leafParents(originalLeaves.size());
    for (std::size_t i = 0; i < originalLeaves.size(); ++i) {
      const InfoNode* cloneSubModule = cloneLeaves[i]->parent;
      if (cloneSubModule->index >= numSubModulesQueued || subQueue[cloneSubModule->index] != cloneSubModule)
        throw std::logic_error("InfomapBase::partitionModuleRecursively(): a leaf of the sub-Infomap is not in one of its top modules");
      leafParents[i] = materializedSubModules[cloneSubModule->index];
    }

    faultinjection::inject(faultinjection::Site::RecursiveMaterialize);

    // Nothing below throws until the sub-Infomap is disposed.
    module.releaseChildren();
    for (std::size_t i = 0; i < originalLeaves.size(); ++i) {
      leafParents[i]->addChild(originalLeaves[i]);
      if (cloneLeaves[i]->subModule != InfoNode::noSubModule)
        originalLeaves[i]->subModule = cloneLeaves[i]->subModule;
    }
    for (auto& newSubModule : ownedSubModules)
      module.addChild(newSubModule.release());

    // module now plays the role the sub-Infomap root did under getInfomapRoot(),
    // but priced where it sits: the sub-Infomap root has no exit codeword, module
    // does, and the entropy correction charges a free parameter for it (#1176).
    module.disposeInfomap();
    module.codelength = calcCodelength(module);
  }
#if INFOMAP_CHECK_INVARIANTS
  // The sub-partition was kept on subCodelength, so the subtree now in its place must price
  // to it (#1279). Only the sub-module terms compare like with like. The index term moved from
  // the sub-Infomap root to module, which prices the same codewords except under the entropy
  // correction: the root has no exit codeword and module does (#1176). The rest of the
  // sub-Infomap's codelength is compared whole, so a tree-level term the parent tree does not
  // charge, such as a module-count preference leaking into the sub-search (#1292), fails here.
  // oldModuleCodelength is calcCodelength(module) by construction above.
  {
    double pricedSubModuleCodelength = 0.0;
    for (const InfoNode* subModule : materializedSubModules)
      pricedSubModuleCodelength += calcCodelength(*subModule);
    checkCodelength(subModuleCodelength, pricedSubModuleCodelength, "keeping a sub-partition");
  }
#endif
  record.indexCodelength = module.codelength;

  spawnPartitionTasks(materializedSubModules, level + 1, record);
}

// Does nothing but spawn, as test/tsan.supp hides what ThreadSanitizer reports in here
void InfomapBase::spawnPartitionTasks(const std::vector<InfoNode*>& subModules, unsigned int level, detail::PartitionTaskRecord& record) const
{
  // Spawn the largest sub-modules first so the dominant subtrees start immediately.
  // Children recurse into the materialized real nodes (disjoint subtrees, no shared
  // sub-Infomap), so the task graph is unchanged and no taskwait is needed.
  std::vector<std::size_t> spawnOrder(subModules.size());
  std::iota(spawnOrder.begin(), spawnOrder.end(), std::size_t { 0 });
  std::sort(spawnOrder.begin(), spawnOrder.end(), [&subModules](std::size_t a, std::size_t b) {
    return subModules[a]->data.flow > subModules[b]->data.flow;
  });

  for (auto subModuleIndex : spawnOrder) {
    // Stop spawning once cancelled (in-flight children bail at their own check).
    if (interruptRequested())
      break;
    InfoNode* subModule = subModules[subModuleIndex];
    detail::PartitionTaskRecord* childRecord = &record.children[subModuleIndex];
    // Small subtrees run inline: spawning them as tasks costs more in task
    // scheduling and idle-thread stealing than their work is worth.
    // NOLINTNEXTLINE(bugprone-branch-clone) -- the branches differ by the task pragma
    if (subModule->childDegree() < minChildDegreeForPartitionTask) {
      partitionModuleRecursively(*subModule, level, *childRecord);
    } else {
#ifdef _OPENMP
#pragma omp task firstprivate(subModule, childRecord)
#endif
      partitionModuleRecursively(*subModule, level, *childRecord);
    }
  }
  // No taskwait needed: child tasks only write their own records, which outlive
  // them, and all tasks complete before the spawning parallel region ends.
}

// ===================================================
// Write output
// ===================================================

void InfomapBase::writeResult(int trial)
{
  writeOutputArtifacts(*this, m_network, OutputPhase::AfterPartition, trial);
}

void InfomapBase::initOptimizer(bool forceNoMemory)
{
  // The value-member root is never pool-freed (isRoot() guards every free path),
  // but it can allocate (e.g. the middle node in replaceChildrenWithOneNode), so
  // it needs this instance's pool. Idempotent: initOptimizer may run twice.
  m_root.m_pool = &m_nodePool;

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // Config::adaptDefaults validates the constraints decidable from the flags alone
  // (teleportation, regularization, Markov time, --meta-data, an explicitly directed
  // flow model). Every input-derived constraint is validated here, because the input
  // type is not known at parse time: for memory and multilayer input this is the sole
  // check rather than a second line of defence, and it is also what catches meta-data
  // dimensions read from the file (#1004). initOptimizer() is the objective dispatch
  // point, so an embedder calling initNetwork directly is caught here too.
  //
  // The flow-model clause is narrower than it reads, and a directed edge list is not
  // what reaches it: *Arcs under an undirected flow model is parsed as undirected and
  // the model stays undirected. After parsing, flowModel is written by
  // configureNetworkMode() and by the two config setters setDirected()/setFlowModel().
  // configureNetworkMode() writes it only when the network was marked as directed input,
  // which happens solely in multilayer expansion; that normally throws on the clause
  // above instead, because expansion assigns state ids that differ from the physical
  // ids, and gets past it only when the expanded map is identity, leaving
  // haveMemoryInput() false so that neither setStateInput() nor setMultilayerInput()
  // runs (fixture intra_identity_states.net). The setters reach this guard because
  // adaptDefaults() runs while a Config is built from flags and never again: on a
  // constructed instance nothing re-validates, so setDirected(true) and
  // setFlowModel(directed) land here rather than at parse time. So does an embedder
  // assigning flowModel on a Config directly, which leaves flowModelIsSet false and is
  // invisible to adaptDefaults even in the Config-then-adaptDefaults order. All four
  // routes are pinned in test_lossy.cpp.
  if (lossy) {
    if (haveMetaData() || haveMemory() || isMultilayerNetwork())
      throw std::runtime_error("--lossy does not support memory, multilayer or meta-data input");
    // undirdir has an undirected steady state but a directed coding, which the lossy
    // objective does not price, and the flag check rejects it too (#1354).
    if (!isUndirectedClustering())
      throw std::runtime_error("--lossy requires undirected flow");
  }
#endif
  if (haveMetaData()) {
    m_optimizer = std::make_unique<InfomapOptimizer<MetaMapEquation>>();
  } else if (haveMemory() && !forceNoMemory) {
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
    if (isRegularizedMultilayerFlow()) {
      m_optimizer = std::make_unique<InfomapOptimizer<RegularizedMultilayerMapEquation>>();
    } else {
      m_optimizer = std::make_unique<InfomapOptimizer<MemMapEquation>>();
    }
#else
    m_optimizer = std::make_unique<InfomapOptimizer<MemMapEquation>>();
#endif
  } else {
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    if (lossy) {
      m_optimizer = std::make_unique<InfomapOptimizer<LossyMapEquation>>();
    } else {
      m_optimizer = std::make_unique<InfomapOptimizer<BiasedMapEquation>>();
    }
#else
    m_optimizer = std::make_unique<InfomapOptimizer<BiasedMapEquation>>();
#endif
  }
  m_optimizer->init(this);
}

} // namespace infomap
