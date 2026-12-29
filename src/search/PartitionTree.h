/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PARTITION_TREE_H_
#define PARTITION_TREE_H_

#include "../config/Config.h"
#include "../core/InfoNode.h"
#include "../core/LeafLevelEdges.h"
#include "../core/ModuleTree.h"
#include "../core/VirtualLeafEdges.h"
#include "../objective/MapEquationBase.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace infomap {

class Network;
struct ColumnarLevel;
struct MetaDataEncodingFlow;

/**
 * The partition of a network as a tree, with its codelength.
 *
 * It has the nodes of the network as leaf nodes, the modules that they are in, the edges between
 * them, and the objective that prices the modules. It does not know how the modules are found:
 * PartitionSearch looks for them with one of the search engines. What only reads a partition, such
 * as the output and the reports, needs no more than this.
 *
 * A search within the tree of another search has a tree of its own, for a part of the network.
 *
 * The functions that make the leaf nodes are in LeafNodes.cpp.
 */
class PartitionTree {
public:
  // For the whole network, or for a part of the network of another tree or its top modules. The
  // settings have to outlive it.
  PartitionTree(const Config& config, bool isWholeNetwork) : m_config(config), m_isWholeNetwork(isWholeNetwork) {}

  PartitionTree(const PartitionTree&) = delete;
  PartitionTree& operator=(const PartitionTree&) = delete;

  const Config& config() const noexcept { return m_config; }

  bool isWholeNetwork() const noexcept { return m_isWholeNetwork; }

  // ===================================================
  // Start
  // ===================================================

  // Make the leaf nodes from a network with flow. With the leaf level of a columnar search of the
  // same network they read their edges from it, where that is possible, and store none.
  void makeLeafNodes(const Network& network, std::shared_ptr<const ColumnarLevel> leafLevel);

  // Make them from the children of a node in another tree, in the order they have there
  void makeLeafNodes(InfoNode& parent, bool onlyLinkedNodes);

  // Read the edges of the nodes in another tree as that one does, to make leaf nodes from them
  void readEdgesOf(const PartitionTree& other) noexcept { m_virtualLeafEdges = other.m_virtualLeafEdges; }

#if INFOMAP_FEATURE_METADATA_ENCODING
  // With --meta-data-encoding the leaf nodes get their flow and their edges from the coded flow,
  // and not from the walk on the network. Set it before the leaf nodes are made.
  void setMetaDataEncodingFlow(std::shared_ptr<const MetaDataEncodingFlow> flow) noexcept { m_metaDataEncodingFlow = std::move(flow); }
  const std::shared_ptr<const MetaDataEncodingFlow>& metaDataEncodingFlow() const noexcept { return m_metaDataEncodingFlow; }
#endif

  void setObjective(std::unique_ptr<MapEquationBase> objective) noexcept { m_objective = std::move(objective); }

  // Give the objective the terms of the leaf nodes, and calculate the codelength with all of them
  // in one module
  void scoreLeafNodes();

  // Whether the flow of the leaf nodes sums to 1, which checkInvariants() then checks. Not
  // checked until this is set.
  void setFlowSumsToOne(bool sumsToOne) noexcept { m_flowSumsToOne = sumsToOne; }

  // ===================================================
  // Nodes
  // ===================================================

  ModuleTree& moduleTree() noexcept { return m_tree; }
  const ModuleTree& moduleTree() const noexcept { return m_tree; }

  InfoNode& root() noexcept { return m_tree.root(); }
  const InfoNode& root() const noexcept { return m_tree.root(); }

  const std::vector<InfoNode*>& leafNodes() const noexcept { return m_tree.leafNodes(); }
  unsigned int numLeafNodes() const noexcept { return m_tree.numLeafNodes(); }

  unsigned int numTopModules() const noexcept { return m_tree.numTopModules(); }
  // Those with more than one child when the search last counted them, which is what it decides by
  unsigned int numNonTrivialTopModules() const noexcept { return m_numNonTrivialTopModules; }
  void setNumNonTrivialTopModules(unsigned int num) noexcept { m_numNonTrivialTopModules = num; }
  void updateNumNonTrivialTopModules() { m_numNonTrivialTopModules = countNonTrivialTopModules(); }
  // Those in the tree as it is, for the reports. A single module with all nodes is trivial too.
  unsigned int countNonTrivialTopModules() const { return numTopModules() == 1 ? 0 : countTopModulesOfManyNodes(); }
  unsigned int countTopModulesOfManyNodes() const;

  bool haveModules() const noexcept { return m_tree.haveModules(); }
  bool haveNonTrivialModules() const noexcept { return numNonTrivialTopModules() > 0; }

  unsigned int maxTreeDepth() const { return m_tree.maxDepth(); }

  /**
   * The depth of the leftmost branch. It takes a step for each level where maxTreeDepth() takes
   * one for each node, which is why the search uses it: consolidateModules() alone calls it
   * ~270k times per web-NotreDame trial. The two are equal only where all leaf nodes are on the
   * same level, as they are while modules are searched for. Never report this value.
   */
  unsigned int depthOfFirstLeaf() const noexcept;

  // Remove all modules, or all modules within the top modules, which leaves those to be scored.
  // Returns the number of levels removed.
  unsigned int removeModules();
  unsigned int removeSubModules();

  // Replace the modules, on any number of levels, by one that has the whole codelength given. The
  // objective is left as it was.
  void putAllNodesInOneModule(double codelength);

  // A hard partition keeps the nodes of a module together: the top modules are the leaf nodes, until
  // the original nodes take their place again
  bool haveHardPartition() const noexcept { return m_tree.haveCollapsedModules(); }
  void useModulesAsLeafNodes();
  void restoreHardPartition();

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // Whether a top module of a lossy run is noise: its naming cost
  // l_i = plogp(P_i) - sum_alpha plogp(p_alpha) exceeds lambda * H_i. The per-module leaf
  // sums (P_i, F_i, H_i) are carried on the module node by consolidateModules.
  bool isLossyNoiseModule(const InfoNode& module) const;

  // The numbers, from 1, of the top modules that are noise modules
  std::vector<unsigned int> noiseTopModules() const;
#endif

  // ===================================================
  // Edges
  // ===================================================

  // The edges of a node. The leaf nodes of a network with its links in factored form have
  // none of their own (see VirtualLeafEdges), and neither have those of a columnar search (see
  // LeafLevelEdges): theirs are written to the scratch space and are valid until it is used
  // again. Every other node returns the edges it stores.
  //
  // While a search stays within the layers (--multilayer-layerwise-start), those leaf
  // nodes have the edges of their own layer only, and so have the modules built from them.
  using EdgeScratch = VirtualLeafEdges::Scratch;
  bool haveVirtualLeafEdges() const noexcept { return m_virtualLeafEdges != nullptr; }
  bool hasVirtualEdges(const InfoNode& node) const noexcept { return m_virtualLeafEdges != nullptr && m_virtualLeafEdges->owns(node); }
  bool hasLeafLevelEdges(const InfoNode& node) const noexcept { return m_tree.leafLevelEdges() != nullptr && m_tree.leafLevelEdges()->owns(node); }
  bool isWithinLayers() const noexcept { return m_isWithinLayers; }
  EdgeRange outEdges(InfoNode& node, EdgeScratch& scratch) const
  {
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->outEdges(node, scratch, leafEdgeScope());
    return hasLeafLevelEdges(node) ? m_tree.leafLevelEdges()->outEdges(node, scratch) : node.outEdges();
  }
  EdgeRange inEdges(InfoNode& node, EdgeScratch& scratch) const
  {
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->inEdges(node, scratch, leafEdgeScope());
    return hasLeafLevelEdges(node) ? m_tree.leafLevelEdges()->inEdges(node, scratch) : node.inEdges();
  }

  // The first node that is accepted among those the node links to, or else those that link to it.
  // Null if there is none.
  template <typename Predicate>
  const InfoNode* findNeighbour(InfoNode& node, Predicate accept) const
  {
    EdgeScratch scratch;
    for (const InfoEdge& edge : outEdges(node, scratch)) {
      if (accept(*edge.neighbour))
        return edge.neighbour;
    }
    for (const InfoEdge& edge : inEdges(node, scratch)) {
      if (accept(*edge.neighbour))
        return edge.neighbour;
    }
    return nullptr;
  }
  unsigned int outDegree(const InfoNode& node) const noexcept
  {
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->outDegree(node, leafEdgeScope());
    return hasLeafLevelEdges(node) ? m_tree.leafLevelEdges()->outDegree(node) : node.outDegree();
  }
  unsigned int inDegree(const InfoNode& node) const noexcept
  {
    if (hasVirtualEdges(node))
      return m_virtualLeafEdges->inDegree(node, leafEdgeScope());
    return hasLeafLevelEdges(node) ? m_tree.leafLevelEdges()->inDegree(node) : node.inDegree();
  }
  unsigned int degree(const InfoNode& node) const noexcept { return outDegree(node) + inDegree(node); }

  // Whether the leaf nodes are those that have their links in factored form
  bool ownsVirtualLeafEdges() const noexcept { return m_tree.virtualLeafEdges() != nullptr; }

  // Makes the leaf nodes have the edges within their layers only, for as long as it exists
  class WithinLayers {
  public:
    explicit WithinLayers(PartitionTree& tree) : m_tree(tree) { m_tree.m_isWithinLayers = true; }
    ~WithinLayers() { m_tree.m_isWithinLayers = false; }
    WithinLayers(const WithinLayers&) = delete;
    WithinLayers& operator=(const WithinLayers&) = delete;

  private:
    PartitionTree& m_tree;
  };

  // ===================================================
  // Codelength
  // ===================================================

  // What a search minimizes. Its running terms are those of the modules that the search is at.
  MapEquationBase& objective() noexcept { return *m_objective; }
  const MapEquationBase& objective() const noexcept { return *m_objective; }

  // Give the objective the terms of the network of the children of the root, which are the leaf
  // nodes only sometimes. Remember which, so that a partition of the leaf nodes is not scored
  // with the terms of a network of modules.
  void initObjectiveForNetwork();

  // Call it with the leaf nodes as children of the root, after removeModules()
  void restoreLeafNetworkTerms()
  {
    if (!m_objectiveTermsAreForLeafNetwork)
      initObjectiveForNetwork();
  }

  // Whether the running terms of the objective are for the leaf nodes, and not for modules
  bool objectiveTermsAreForLeafNetwork() const noexcept { return m_objectiveTermsAreForLeafNetwork; }

  // The codelength of the tree
  double getHierarchicalCodelength() const noexcept { return m_hierarchicalCodelength; }
  void setHierarchicalCodelength(double codelength) noexcept { m_hierarchicalCodelength = codelength; }

  // Take it from the tree as it is
  void scoreTree() { m_hierarchicalCodelength = calcCodelengthOnTree(root(), true); }

  // The part of it for the root. The objective has it, except for a tree that is scored without it,
  // as the columnar search does with codes and corrections that the objective does not have.
  double getIndexCodelengthOfTree() const { return m_haveIndexCodelengthOfTree ? m_indexCodelengthOfTree : objective().getIndexCodelength(); }
  void setIndexCodelengthOfTree(double codelength) noexcept
  {
    m_indexCodelengthOfTree = codelength;
    m_haveIndexCodelengthOfTree = true;
  }
  void useIndexCodelengthOfObjective() noexcept { m_haveIndexCodelengthOfTree = false; }

  // The codelength with all nodes in one module
  double getOneLevelCodelength() const noexcept { return m_oneLevelCodelength; }

  // The one-level codelength to compare the partition with. A lossy search has the lossless one
  // here, which does not depend on lambda, and prices one module as any other in its own.
  double referenceOneLevelCodelength() const
  {
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    if (m_config.lossy)
      return objective().getOneLevelLossless();
#endif
    return getOneLevelCodelength();
  }

  // How much shorter the codelength is than with one module, as a part of the latter
  double relativeCodelengthSavings() const
  {
    const auto oneLevelCodelength = referenceOneLevelCodelength();
    return oneLevelCodelength < 1e-16 ? 0 : 1.0 - getHierarchicalCodelength() / oneLevelCodelength;
  }

  double calcCodelength(const InfoNode& parent) const { return objective().calcCodelength(parent); }

  double calcTreeCodelengthCost(unsigned int numTopModules) const { return objective().calcTreeCodelengthCost(numTopModules); }

  /**
   * Calculate and store the codelength of every module in the tree
   * @param includeRoot also calculate the codelength of the root
   * @return the hierarchical codelength
   */
  double calcCodelengthOnTree(InfoNode& root, bool includeRoot = true) const;

  // The setting, but 0 when the objective has no term for the number of modules. The search must
  // not hold back for a preference that the codelength does not have.
  unsigned int preferredNumberOfModules() const { return objective().hasParameters() ? m_config.preferredNumberOfModules : 0; }

  // ===================================================
  // The network
  // ===================================================

  // False in the tree of a part of the network
  bool networkHasLinks() const noexcept { return m_networkHasLinks; }

  // Of the link weights: the entropy rate of a walk on them, and the largest entropy of a node
  double entropyRate() const noexcept { return m_entropyRate; }
  double maxEntropy() const noexcept { return m_maxEntropy; }
  // The largest flow of a leaf node
  double maxFlow() const noexcept { return m_maxFlow; }

  // The scale of enter and exit flow. They are built from link flow scaled by the Markov time, so
  // their rounding grows with it, and so does the tolerance of every check on them.
  double rateScale() const { return std::max(1.0, m_config.markovTime); }

  bool flowSumsToOne() const noexcept { return m_flowSumsToOne; }

private:
  void addNodes(const Network& network);

  VirtualLeafEdges::Scope leafEdgeScope() const noexcept
  {
    return m_isWithinLayers ? VirtualLeafEdges::Scope::WithinLayer : VirtualLeafEdges::Scope::All;
  }

  const Config& m_config;
  const bool m_isWholeNetwork;

  // --- Nodes and edges ---
  ModuleTree m_tree;
  unsigned int m_numNonTrivialTopModules = 0;
  // Those of this tree, or of the one that it is made from: see readEdgesOf()
  const VirtualLeafEdges* m_virtualLeafEdges = nullptr;
  // See WithinLayers
  bool m_isWithinLayers = false;
#if INFOMAP_FEATURE_METADATA_ENCODING
  std::shared_ptr<const MetaDataEncodingFlow> m_metaDataEncodingFlow;
#endif

  // --- The network ---
  bool m_networkHasLinks = false;
  bool m_flowSumsToOne = false;
  double m_entropyRate = 0.0;
  double m_maxEntropy = 0.0;
  double m_maxFlow = 0.0;

  // --- The codelength ---
  std::unique_ptr<MapEquationBase> m_objective;
  bool m_objectiveTermsAreForLeafNetwork = false;
  double m_oneLevelCodelength = 0.0;
  double m_hierarchicalCodelength = 0.0;
  double m_indexCodelengthOfTree = 0.0;
  bool m_haveIndexCodelengthOfTree = false;
};

} // namespace infomap

#endif // PARTITION_TREE_H_
