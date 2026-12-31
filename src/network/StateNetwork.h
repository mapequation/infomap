/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef STATE_NETWORK_H_
#define STATE_NETWORK_H_

#include "IdMap.h"
#include "NetworkSource.h"
#include "StateLinks.h"
#include "TeleportGroups.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

class StateNetwork {
public:
  // The name of a state node, which few networks give: one pointer until there is one
  class NodeName {
  public:
    NodeName() = default;
    NodeName(std::string name) : m_name(name.empty() ? nullptr : std::make_unique<std::string>(std::move(name))) {}
    NodeName(const NodeName& other) : m_name(other.m_name ? std::make_unique<std::string>(*other.m_name) : nullptr) {}
    NodeName(NodeName&&) noexcept = default;
    NodeName& operator=(NodeName other) noexcept
    {
      m_name.swap(other.m_name);
      return *this;
    }

    bool empty() const noexcept { return !m_name; }
    const std::string& str() const noexcept
    {
      static const std::string none;
      return m_name ? *m_name : none;
    }
    operator const std::string&() const noexcept { return str(); }

  private:
    std::unique_ptr<std::string> m_name;
  };

  struct StateNode {
    unsigned int id = 0;
    unsigned int physicalId = 0;
    unsigned int layerId = 0;
    // Whether where the teleportation out of the node lands depends on the node: within its layer in
    // the regularized multilayer flow, and else as in teleportGroups()
    bool teleportsInGroups = false;
    NodeName name;
    double weight = 1.0; // as entered: the next run reads it again
    double teleportWeight = 0.0; // share of the teleportation that lands here, set by the flow
    double flow = 0.0;
    double enterFlow = 0.0;
    double exitFlow = 0.0;
    double teleFlow = 0.0;

    StateNode(unsigned int id = 0) : id(id), physicalId(id) {}

    StateNode(unsigned int id, unsigned int physicalId) : id(id), physicalId(physicalId) {}

    StateNode(unsigned int id, unsigned int physicalId, std::string name) : id(id), physicalId(physicalId), name(std::move(name)) {}

    bool operator==(const StateNode& rhs) const { return id == rhs.id; }
    bool operator!=(const StateNode& rhs) const { return id != rhs.id; }
    bool operator<(const StateNode& rhs) const { return id < rhs.id; }
  };

  struct PhysNode {
    unsigned int physId = 0;
    // Whether the weight was given, as in a *Vertices record. Only then does it
    // replace a weight already set on the state node.
    bool hasWeight = false;
    double weight = 1.0;
    PhysNode(unsigned int physId) : physId(physId) {}
    PhysNode(unsigned int physId, double weight) : physId(physId), weight(weight) {}
    PhysNode(double weight = 1.0) : weight(weight) {}
  };

  // Unique state id to state node
  using NodeMap = IdMap<StateNode>;

  // The outcome of the power iteration for the flow, if there was one
  struct FlowConvergence {
    bool haveIteration = false;
    // The error is within tolerance or at the rounding floor, which can be so also when the
    // last allowed iteration is the one that gets there
    bool converged = true;
    unsigned int iterations = 0;
    double error = 0.0;
    // The plain iteration's change shrank by this factor per step: an estimate of the
    // walk's second-largest eigenvalue, so how slowly it mixes. NaN if never measured.
    double rate = std::numeric_limits<double>::quiet_NaN();
    // How many steps had their result mixed with earlier ones
    unsigned int acceleratedIterations = 0;
  };

  using ImplicitLinks = infomap::ImplicitLinks;

protected:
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
  // Built for the nodes there are when they are read
  StateLinks m_links;
  // Links that are lighter than this are ignored
  double m_weightThreshold = 0.0;
  bool m_skipSelfLinks = false;
  // Attributes
  IdMap<std::string> m_names;
  // The weight of the links between layers in the prior of the regularized flow, relative to
  // interLayerPrior() with strength 1 and links of weight 1
  double m_interLayerPriorWeight = 0.0;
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

  // Kept here so that it outlives the flow calculation and reaches the run reports
  FlowConvergence m_flowConvergence;

  TeleportGroups m_teleportGroups;

  // Links of weight 0 between state nodes, by id. They take no flow, but say that the target
  // remembers the node of the source, for a state that no other link leads to.
  std::vector<std::pair<unsigned int, unsigned int>> m_memoryLinks;

  // By node index, and empty when every node has Markov time 1
  std::vector<double> m_nodeMarkovTimes;
  bool m_linksTakeSmallerMarkovTime = false;

  // Bipartite
  unsigned int m_bipartiteStartId = 0;

  // Multilayer
  std::set<unsigned int> m_layers;

public:
  StateNetwork() = default;
  virtual ~StateNetwork() = default;

  StateNetwork(const StateNetwork&) = delete;
  StateNetwork& operator=(const StateNetwork&) = delete;
  StateNetwork(StateNetwork&&) = delete;
  StateNetwork& operator=(StateNetwork&&) = delete;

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
   * Give each physical node a state without links, unless it has one, which stands for all states that
   * the network does not have. The regularized flow of a memory network visits them. They come after
   * the nodes there are, with the weight 0, and builds the links if they are not.
   */
  void addUnobservedStates();

  /**
   * Remove link
   * Note: It will not remove nodes if they become dangling
   */
  bool removeLink(unsigned int sourceId, unsigned int targetId);

  /**
   * Clear all network data and reset to default state.
   */
  virtual void clear();

  /**
   * Clear link data but keep node data.
   */
  virtual void clearLinks();
  // Free the weights of the links, for a network that is not used again. The flow stays.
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
  void finalizeLinks();
  // Reading the links builds them first, also through a const reference: the network is the
  // same before and after, and only held in another form. So the first read after an edit
  // must not run at the same time as another one.
  void ensureFinalized() const
  {
    if (!m_links.isBuilt()) const_cast<StateNetwork*>(this)->finalizeLinks();
  }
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
  // fn(srcIndex, targetIndex, weight, flow) in (src,tgt) order
  template <typename Fn>
  void forEachLink(Fn&& fn) const
  {
    ensureFinalized();
    m_links.forEach(std::forward<Fn>(fn));
  }
  // fn(srcIndex, targetIndex, flow) in the same order, also when the weights are released
  template <typename Fn>
  void forEachLinkFlow(Fn&& fn) const
  {
    ensureFinalized();
    m_links.forEachFlow(std::forward<Fn>(fn));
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

  // --- What the flow calculation writes. It changes no nodes or links, only their flow. ---
  // fn(node, index), in id order
  template <typename Fn>
  void updateNodeFlow(Fn&& fn)
  {
    unsigned int index = 0;
    for (auto& node : m_nodes)
      fn(node.second, index++);
  }
  void setLinkFlow(std::size_t link, double flow) { m_links.setFlow(link, flow); }
  // The scales that give the flow of links in factored form
  ImplicitLinks& implicitLinksToScale() { return m_links.factored(); }
  void setFlowConvergence(const FlowConvergence& convergence) { m_flowConvergence = convergence; }
  // Calls fn(source, target), by node index, for the links of weight 0 that only say what the target
  // remembers. The links have to be built.
  template <typename Fn>
  void forEachMemoryLink(Fn&& fn) const
  {
    for (const auto& link : m_memoryLinks) {
      if (m_nodes.count(link.first) != 0 && m_nodes.count(link.second) != 0)
        fn(indexOfId(link.first), indexOfId(link.second));
    }
  }
  // From the regularized flow of a memory network, and empty otherwise. The nodes that teleport in
  // groups are then each in the group of their layer.
  const TeleportGroups& teleportGroups() const { return m_teleportGroups; }
  void setTeleportGroups(TeleportGroups groups) { m_teleportGroups = std::move(groups); }
  // The Markov time of each node, by index, or none when it is 1 for all. A link has that of its
  // source. Under undirected flow it has the smaller one of its two ends, so that it does not
  // depend on the direction it is listed in.
  void setNodeMarkovTimes(std::vector<double> markovTimes, bool isUndirected);

  // --- The link flow that the map equation codes, which Markov time scales. The flow of the
  // network stays that of Markov time 1, as getLinks(flow=True) and the output report it. ---
  double codedLinkFlow(unsigned int source, unsigned int target, double flow) const
  {
    if (m_nodeMarkovTimes.empty())
      return flow;
    const double markovTime = m_nodeMarkovTimes[source];
    return flow * (m_linksTakeSmallerMarkovTime ? std::min(markovTime, m_nodeMarkovTimes[target]) : markovTime);
  }
  // fn(srcIndex, targetIndex, codedFlow) in (src,tgt) order
  template <typename Fn>
  void forEachCodedLink(Fn&& fn) const
  {
    forEachLinkFlow([&](unsigned int source, unsigned int target, double flow) {
      fn(source, target, codedLinkFlow(source, target, flow));
    });
  }

  std::shared_ptr<const ImplicitLinks> sharedImplicitLinks() const { return m_links.sharedFactored(); }
  // Replace the factored form by the links it stands for, as links of their own.
  // Everything that edits links or reads them through the CSR arrays calls this first.
  void materializeImplicitLinks() { m_links.listFactoredLinks(); }
  // The sum of the flow on all links
  double sumLinkFlow() const;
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
  //! Whether a power iteration ran and recorded its outcome.
  bool haveFlowConvergence() const { return m_flowConvergence.haveIteration; }
  //! Whether the power iteration's final error is within the flow tolerance. True also
  //! when tolerance is reached on the last allowed iteration, and when no iteration ran.
  bool flowConverged() const { return m_flowConvergence.converged; }
  unsigned int flowIterations() const { return m_flowConvergence.iterations; }
  double flowError() const { return m_flowConvergence.error; }
  //! The plain power iteration's change shrank by this factor per step, before any
  //! acceleration: an estimate of the walk's second-largest eigenvalue, so how slowly it
  //! mixes. NaN if no step was measured.
  double flowRate() const { return m_flowConvergence.rate; }
  //! Whether the iteration was slow enough to be accelerated.
  bool flowAccelerated() const { return m_flowConvergence.acceleratedIterations > 0; }
  //! How many of the iterations were accelerated. Fewer than all of the slow ones when
  //! acceleration did not pay for its cost and the iteration went on without it.
  unsigned int flowAcceleratedIterations() const { return m_flowConvergence.acceleratedIterations; }

  bool haveNodeWeights() const { return m_input.haveNodeWeights; }
  bool haveStateNodeWeights() const { return m_input.haveStateNodeWeights; }
  bool haveFileInput() const { return m_input.isFromFile; }
  void setHaveNodeWeights() { m_input.haveNodeWeights = true; }
  void setHaveStateNodeWeights() { m_input.haveStateNodeWeights = true; }
  void setHaveFileInput() { m_input.isFromFile = true; }
  void setHaveHigherOrderInput() { m_input.askedForHigherOrder = true; }

  virtual const std::map<unsigned int, std::vector<int>>& metaData() const = 0;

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

protected:
  std::pair<NodeMap::iterator, bool> addStateNodeWithAutogeneratedId(unsigned int physId);

  std::pair<NodeMap::iterator, bool> addStateNodeWithDeterministicId(unsigned int physId, unsigned int layerId, unsigned int numLayersLog2);

  // The totals of the links, which are built first unless they are held in the editable form
  const StateLinks::Totals& mergedTotals() const;
  std::vector<unsigned int> sortedNodeIds() const;
  void compactNodes();
  // Free the map of physical nodes when the state nodes tell the same
  void releasePhysicalNodes();
  // Fill it again before a node is added, to know which physical nodes are new
  void restorePhysicalNodes();
  void addNodeIfNew(unsigned int id);
  void addPhysicalNodeIfNew(unsigned int physId);
};

} // namespace infomap

#endif // STATE_NETWORK_H_
