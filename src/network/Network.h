/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef NETWORK_H_
#define NETWORK_H_

#include "../config/Config.h"
#include "CsrLinks.h"
#include "IdMap.h"
#include "ImplicitLinks.h"
#include "InitialPartition.h"
#include "InputIdentity.h"
#include "LayerNodes.h"
#include "MultilayerExpansion.h"
#include "NetworkSource.h"
#include "StateLinks.h"
#include "StateNode.h"

#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace infomap {

/**
 * The nodes and links to partition, as read from files or added one by one.
 *
 * The links are between state nodes. In a first-order network, each physical node is one state
 * node with the same id. Links within and between the layers of a multilayer network are kept as
 * entered until postProcessInputData() makes state nodes and links from them.
 */
class Network {
public:
  // Unique state id to state node
  using NodeMap = IdMap<StateNode>;

  using ImplicitLinks = infomap::ImplicitLinks;

  Network() : Network(Config()) {}
  explicit Network(const Config& config) { setConfig(config); }
  explicit Network(const std::string& flags) : Network(Config(flags)) {}

  Network(const Network&) = delete;
  Network& operator=(const Network&) = delete;
  Network(Network&&) = delete;
  Network& operator=(Network&&) = delete;

  void setConfig(Config config);
  const Config& config() const { return m_config; }

  // Mutators
  std::pair<NodeMap::iterator, bool> addStateNode(const StateNode& node);
  std::pair<NodeMap::iterator, bool> addStateNode(unsigned int id, unsigned int physId);
  std::pair<NodeMap::iterator, bool> addStateNode(unsigned int id, unsigned int physId, std::string name);
  // A given weight is the state node's weight, as the third field of a *States
  // line is, and replaces any weight the state node already had.
  std::pair<NodeMap::iterator, bool> addStateNode(unsigned int id, unsigned int physId, double weight);
  std::pair<NodeMap::iterator, bool> addStateNode(unsigned int id, unsigned int physId, std::string name, double weight);
  std::pair<NodeMap::iterator, bool> addNode(unsigned int id);
  std::pair<NodeMap::iterator, bool> addNode(unsigned int id, std::string name);
  std::pair<NodeMap::iterator, bool> addNode(unsigned int id, double weight);
  std::pair<NodeMap::iterator, bool> addNode(unsigned int id, std::string, double weight);
  PhysNode& addPhysicalNode(unsigned int physId);
  PhysNode& addPhysicalNode(unsigned int physId, double weight);
  PhysNode& addPhysicalNode(unsigned int physId, const std::string& name);
  PhysNode& addPhysicalNode(unsigned int physId, double weight, const std::string& name);
  std::pair<IdMap<std::string>::iterator, bool> addName(unsigned int id, const std::string&);
  bool addLink(unsigned int sourceId, unsigned int targetId, double weight = 1.0);
  bool addLink(unsigned int sourceId, unsigned int targetId, unsigned long weight);

  /**
   * Remove link
   * Note: It will not remove nodes if they become dangling
   */
  bool removeLink(unsigned int sourceId, unsigned int targetId);

  /**
   * Clear all network data and reset to default state.
   */
  void clear();

  /**
   * Clear link data but keep node data.
   */
  void clearLinks();
  // Free the weights of the links, for a network that is not used again
  void releaseLinkWeights() { m_links.releaseWeights(); }

  /**
   * Clear node data but keep the names, when the links are cleared too.
   */
  void clearNodes();

  // Getters
  const NodeMap& nodes() const { return m_nodes; }
  unsigned int numNodes() const { return static_cast<unsigned int>(m_nodes.size()); }
  unsigned int numPhysicalNodes() const { return m_numPhysicalNodesFound; }
  // Empty for first-order networks once their input is processed
  const IdMap<PhysNode>& physicalNodes() const { return m_physNodes; }
  const IdMap<std::string>& physicalNames() const { return m_names; }
  // The file that all of the network is from, if there is one
  const NetworkSource& source() const noexcept { return m_source; }

  // --- CSR link storage access (internal; valid after finalize). External callers
  // read links through getLinks()/getLinkResults(), which serve the consumed CSR store. ---
  // Reading the links builds them first, also through a const reference: the network is the
  // same before and after, and only held in another form. So the first read after an edit
  // must not run at the same time as another one. After it, threads can read all of the network.
  void finalizeLinks() const;
  unsigned int nodeId(unsigned int index) const { return m_links.nodeIds()[index]; }
  unsigned int indexOfId(unsigned int id) const;
  unsigned int outDegree(unsigned int index) const
  {
    return m_links.isFactored() ? m_links.factored().outDegree(index) : m_links.rows().outDegree(index);
  }
  bool isDangling(unsigned int index) const
  {
    return m_links.isFactored() ? !m_links.factored().hasLinks(index) : m_links.rows().outDegree(index) == 0;
  }
  // fn(srcIndex, targetIndex, weight) in (src,tgt) order
  template <typename Fn>
  void forEachLink(Fn&& fn) const
  {
    finalizeLinks();
    m_links.forEach(std::forward<Fn>(fn));
  }
  // fn(srcIndex, targetIndex) in the same order, also when the weights are released
  template <typename Fn>
  void forEachLinkEnds(Fn&& fn) const
  {
    finalizeLinks();
    m_links.forEachEnds(std::forward<Fn>(fn));
  }
  // Whether the network has any links, in whichever form
  bool haveStoredLinks() const { return !m_links.empty(); }
  // Give a network without links the ones that a factored form stands for
  void setImplicitLinks(std::unique_ptr<ImplicitLinks::Build> build, unsigned long long numLinks, unsigned int numSelfLinks);
  // Whether the links are kept in factored form (see ImplicitLinks)
  bool haveImplicitLinks() const { return m_links.isFactored(); }
  const ImplicitLinks& implicitLinks() const { return m_links.factored(); }
  // The links listed one by one, by node index. Empty for links in factored form.
  const CsrLinks& links() const { return m_links.rows(); }
  // Another number when the links or the nodes they are between have changed, or are read in
  // another view. What is kept by index is of the network as long as this is the same.
  unsigned long revision() const
  {
    finalizeLinks();
    return m_links.revision();
  }

  std::shared_ptr<const ImplicitLinks> sharedImplicitLinks() const { return m_links.sharedFactored(); }
  // Replace the factored form by the links it stands for, as links of their own.
  // Everything that edits links or reads them through the CSR arrays calls this first.
  void materializeImplicitLinks() { m_links.listFactoredLinks(); }
  // Duplicate links are summed on input only when they have the same direction, so a link
  // a b and its opposite link b a are two links of the stored network. A run with the
  // undirected coding calls this with true before its flow, to read them as one link; any
  // other run calls it with false and reads the links as entered.
  void useUndirectedLinkView(bool undirected);

  // The counts are known when parallel links are merged, so reading them builds the links.
  // Links held in the editable form are merged at once.
  unsigned int numAggregatedLinks() const;
  unsigned int numLinks() const;
  unsigned int numSelfLinks() const;
  double sumLinkWeight() const;
  double sumSelfLinkWeight() const;
  // Use convention of counting self-links only once, treating them as directed
  double sumWeightedDegree() const { return 2 * sumLinkWeight() - sumSelfLinkWeight(); }
  unsigned int sumDegree() const { return 2 * numLinks() - numSelfLinks(); }
  // By node id, for the nodes that have links
  std::map<unsigned int, double>& outWeights();
  std::map<unsigned int, std::string> names() const { return { m_names.begin(), m_names.end() }; }
  // The name of a physical node, null if it has none
  const std::string* findName(unsigned int physId) const
  {
    const auto entry = m_names.find(physId);
    return entry != m_names.end() ? &entry->second : nullptr;
  }

  bool haveNodeWeights() const { return m_input.haveNodeWeights; }
  bool haveStateNodeWeights() const { return m_input.haveStateNodeWeights; }
  bool haveFileInput() const { return m_input.isFromFile; }
  void setHaveStateNodeWeights() { m_input.haveStateNodeWeights = true; }
  void setHaveHigherOrderInput() { m_input.askedForHigherOrder = true; }

  bool haveDirectedInput() const { return m_input.isDirected; }
  // Otherwise the links of a multilayer network are those of the input, also between the layers
  bool isExpandedFromLayers() const { return m_input.isExpanded; }
  bool haveMemoryInput() const { return m_input.haveMemory; }
  bool higherOrderInputMethodCalled() const { return m_input.askedForHigherOrder; }
  // Bipartite
  bool isBipartite() const { return m_bipartiteStartId > 0; }
  unsigned int bipartiteStartId() const { return m_bipartiteStartId; }
  void setBipartiteStartId(unsigned int value) { m_bipartiteStartId = value; }
  // Multilayer
  unsigned int numLayers() const { return static_cast<unsigned int>(m_layers.size()); }
  const std::set<unsigned int>& layers() const { return m_layers; }
  // The weight of the link from a state node to its physical node in another layer that the prior of
  // the regularized flow adds. ln(L) / L keeps the L layers of the node connected.
  double interLayerPrior(unsigned int numLayersOfNode) const { return m_interLayerPriorWeight * std::log(numLayersOfNode) / numLayersOfNode; }
  void setInterLayerPriorWeight(double weight) { m_interLayerPriorWeight = weight; }

  /**
   * Parse network data from file and generate network
   * @param filename input network
   * @param accumulate add to possibly existing network data (default), else clear before.
   */
  void readInputData(std::string filename = "", bool accumulate = true);

  /**
   * Init categorical meta data on all nodes from a file with the following format:
   * # nodeId metaData
   * 1 1
   * 2 1
   * 3 2
   * 4 2
   * 5 3
   * @param filename input filename for metadata
   */
  void readMetaData(const std::string& filename);

  unsigned int numMetaDataColumns() const { return m_numMetaDataColumns; }
  const std::map<unsigned int, std::vector<int>>& metaData() const { return m_metaData; }

  void addInitialPartitionPath(unsigned int nodeId, const Path& path, TreeLeafIdType idType);
  const TreePaths& initialPartitionPaths() const { return m_initialPartitionPaths; }
  // The files the last readInputData() and readMetaData() read.
  const InputIdentity& inputIdentity() const { return m_inputIdentity; }
  const InputIdentity& metaDataIdentity() const { return m_metaDataIdentity; }
  bool haveSimulatedInterLayerLinks() const { return m_haveSimulatedInterLayerLinks; }

  // Whether the network has links that the options would have left out, had they been set when the
  // links were added. Links within the layers are not: each run adds them with its own options.
  bool haveLinksThatAreLeftOutBy(double weightThreshold, bool noSelfLinks) const;

  bool isMultilayerNetwork() const { return !m_layerNodes.empty(); }
  const LayerNodes& layerNodes() const { return m_layerNodes; }

  void postProcessInputData();
  void generateStateNetworkFromMultilayer();

  /**
   * Create state node corresponding to this multilayer node if not already exist
   * @return state node id
   */
  unsigned int addMultilayerNode(LayerNode node, double weight = 1.0);

  /**
   * As above with a given state id, recording a name on the state node it creates. The multilayer
   * import paths in the bindings build their state nodes here rather than via
   * addStateNode, so a per-state name from the source graph comes in here. An already existing state node keeps its
   * name, as with addStateNode.
   */
  unsigned int addMultilayerNode(unsigned int stateId, LayerNode node, double weight, std::string name = {});

  void addMultilayerLink(LayerNode source, LayerNode target, double weight);
  void addMultilayerLink(unsigned int sourceState, LayerNode source, unsigned int targetState, LayerNode target, double weight);

  /**
   * Create an intra-layer link
   */
  void addMultilayerIntraLink(unsigned int layer, unsigned int n1, unsigned int n2, double weight);

  /**
   * Create links between the source (layer, n) and (targetLayer, m) for all m connected to n in the target layer.
   * The weight is distributed proportionally, when the multilayer network is expanded.
   */
  void addMultilayerInterLink(LayerNode source, unsigned int targetLayer, double interWeight);

  void addMetaData(unsigned int nodeId, int meta);

  void addMetaData(unsigned int nodeId, const std::vector<int>& metaData);

  // Replaces all of it
  void setMetaData(std::map<unsigned int, std::vector<int>> metaData);

private:
  Config m_config;

  // Told of every change by the functions that make one. What the network does on its own,
  // such as reading a file, puts back what the source was before it.
  NetworkSource m_source;
  // What the input had, which the nodes and links do not tell afterwards. Together, so that a
  // network that is cleared forgets all of it.
  struct InputTraits {
    bool isFromFile = false;
    bool isDirected = false;
    bool haveMemory = false; // A state node with another id than its physical node
    bool askedForHigherOrder = false;
    bool haveNodeWeights = false;
    bool haveStateNodeWeights = false;
    bool haveStateLinks = false; // Links added or removed between state nodes, not within layers
    bool isExpanded = false; // State nodes and links made from links within layers
  };
  InputTraits m_input;
  NodeMap m_nodes; // Nodes indexed by state id (equal physical id for first-order networks)
  // Built for the nodes there are when they are first read, so also by a const function
  mutable StateLinks m_links;
  // Attributes
  IdMap<std::string> m_names;
  IdMap<PhysNode> m_physNodes;
  // Unique physical-id count, tracked independently of m_physNodes so the map
  // can be released once redundant (postProcessInputData, first-order input)
  // while numPhysicalNodes() stays correct.
  unsigned int m_numPhysicalNodesFound = 0;
  bool m_physNodesAreReleased = false;
  // Bit i set => id i is already in m_nodes (m_physNodes). Lets addLink skip the
  // lookup for ids it has seen before. A clear bit says nothing: ids too large for the
  // bitmap are looked up in the map as before.
  struct KnownIds {
    std::vector<bool> bits;
    bool contains(unsigned int id) const { return id < bits.size() && bits[id]; }
    void insert(unsigned int id, std::size_t numKnown);
    void clear() { std::vector<bool>().swap(bits); }
  };
  KnownIds m_knownNodeIds;
  KnownIds m_knownPhysIds;

  // Bipartite
  unsigned int m_bipartiteStartId = 0;

  // Multilayer
  MultilayerInput m_multilayerInput; // until the state network is made from it
  // What the state network is made from, if it can be made again for a run with other settings
  // or more links. The command line makes one run and does not keep it.
  MultilayerInput m_expandedInput;
  Config m_expandedWith;
  bool m_isExpanded = false;
  // The state nodes that the expansion made. They keep their ids when it is made again.
  std::vector<unsigned int> m_expandedNodes;
  // Those that still have the weight of the last expansion, while a new one is made
  std::unordered_set<unsigned int> m_nodesToWeigh;
  bool m_isExpanding = false;
  LayerNodes m_layerNodes;
  std::set<unsigned int> m_layers;
  unsigned int m_numInterLayerLinks = 0;
  unsigned int m_numIntraLayerLinks = 0;

  // The weight of the links between layers in the prior of the regularized flow, relative to
  // interLayerPrior() with strength 1 and links of weight 1
  double m_interLayerPriorWeight = 0.0;

  unsigned int m_multilayerStateIdBitShift = 0;

  // Meta data
  std::map<unsigned int, std::vector<int>> m_metaData;
  unsigned int m_numMetaDataColumns = 0;

  // Embedded initial partition paths (from JSON nodes[].path / states[].path).
  // Hierarchical, reusing the same TreePaths model as a .tree cluster file.
  // Internal plumbing (JSON parser -> initTrialPartition); not a binding API.
  TreePaths m_initialPartitionPaths;

  InputIdentity m_inputIdentity;
  InputIdentity m_metaDataIdentity;
  // Whether the inter-layer links were simulated by relaxation, as they are for intra-layer
  // links given without inter-layer links. Only then are the relax rate and limits read.
  bool m_haveSimulatedInterLayerLinks = false;

  std::pair<NodeMap::iterator, bool> addStateNodeWithAutogeneratedId(unsigned int physId);

  std::pair<NodeMap::iterator, bool> addStateNodeWithDeterministicId(LayerNode node, unsigned int numLayersLog2);

  // The totals of the links, which are built first unless they are held in the editable form
  const StateLinks::Totals& mergedTotals() const;
  std::vector<unsigned int> sortedNodeIds() const;
  void compactNodes() const;
  // Free the map of physical nodes when the state nodes tell the same
  void releasePhysicalNodes();
  // Fill it again before a node is added, to know which physical nodes are new
  void restorePhysicalNodes();
  void addNodeIfNew(unsigned int id);
  void addPhysicalNodeIfNew(unsigned int physId);

  // Let `read` add what is in a file, and return the identity of the file. What it adds does not
  // count as build calls to the source of the network, unless it fails.
  template <typename Read>
  InputIdentity readFile(Read read);

  void startExpansionOver();
  // For a network with the links given between state nodes, which the regularized flow needs a prior
  // to: take the links as the input to an expansion, and put them back as they were
  void takeLinksAsMultilayerInput();
  void restoreLinksFrom(MultilayerInput input);
  // The links within and between the layers, to take apart
  MultilayerInput inputToExpand();
  void addLinksExpandedFrom(MultilayerInput& input);
  // Without memory each physical node is a state node, also one without links
  void movePhysicalNodesToStateNodes();
  unsigned int registerMultilayerNode(StateNode& stateNode, LayerNode node, double weight);

  void printSummary();
};

} // namespace infomap

#endif // NETWORK_H_
