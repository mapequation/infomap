/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef STATE_NETWORK_H_
#define STATE_NETWORK_H_

#include "CsrLinks.h"
#include "IdMap.h"
#include "ImplicitLinks.h"
#include "../io/Config.h"
#include <algorithm>
#include <string>
#include <limits>
#include <map>
#include <memory>
#include <utility>
#include <vector>
#include <set>
#include <utility>

namespace infomap {

class StateNetwork {
public:
  // The name of a state node, which few networks give: one pointer until there is one
  class NodeName {
  public:
    NodeName() = default;
    NodeName(std::string name) : m_name(name.empty() ? nullptr : new std::string(std::move(name))) {}
    NodeName(const NodeName& other) : m_name(other.m_name ? new std::string(*other.m_name) : nullptr) {}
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
    // Whether the teleportation out of the node stays in its layer (regularized multilayer flow)
    bool teleportsWithinLayer = false;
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
    // replace a weight already set on the state node (#1183).
    bool hasWeight = false;
    double weight = 1.0;
    PhysNode(unsigned int physId) : physId(physId) {}
    PhysNode(unsigned int physId, double weight) : physId(physId), weight(weight) {}
    PhysNode(double weight = 1.0) : weight(weight) {}
  };

  struct LinkData {
    double weight = 1.0;
    double flow = 0.0;

    LinkData(double weight = 1.0) : weight(weight) {}

    LinkData& operator+=(double w)
    {
      weight += w;
      return *this;
    }
  };

  struct StateLink {
    StateLink(unsigned int sourceIndex = 0, unsigned int targetIndex = 0, double weight = 0.0)
        : source(sourceIndex),
          target(targetIndex),
          weight(weight),
          flow(weight) {}

    unsigned int source;
    unsigned int target;
    double weight;
    double flow;
  };

  // Unique state id to state node
  using NodeMap = IdMap<StateNode>;
  // Links keyed by state id. StateNode keys were only ever compared by id
  // (and never updated past construction), so plain ids give the same
  // iteration order at a fraction of the per-link footprint.
  using OutLinkMap = std::map<unsigned int, LinkData>;
  using NodeLinkMap = std::map<unsigned int, OutLinkMap>;

#ifndef SWIG
  // Sums and counts of the links added. A link merged into a parallel link counts once.
  struct LinkTotals {
    unsigned int numLinks = 0;
    unsigned int numAggregatedLinks = 0;
    double sumLinkWeight = 0.0;
    // Distinct self-links after aggregation, like numLinks, so that sumDegree()
    // compares like with like. numSelfLinksFound counts every occurrence.
    unsigned int numSelfLinks = 0;
    unsigned int numSelfLinksFound = 0;
    double sumSelfLinkWeight = 0.0;
    double linkWeightAdded = 0.0;
    // Below the weight threshold
    unsigned int numLinksIgnored = 0;
    double linkWeightIgnored = 0.0;
  };

  // The outcome of the power iteration for the flow, if there was one
  struct FlowConvergence {
    bool haveIteration = false;
    bool converged = true;
    unsigned int iterations = 0;
    double error = 0.0;
    double rate = std::numeric_limits<double>::quiet_NaN();
    unsigned int acceleratedIterations = 0;
  };

  using ImplicitLinks = infomap::ImplicitLinks;
#endif

protected:
  // Config
  Config m_config;
  // Network
  bool m_haveDirectedInput = false;
  bool m_haveMemoryInput = false;
  bool m_higherOrderInputMethodCalled = false;
  NodeMap m_nodes; // Nodes indexed by state id (equal physical id for first-order networks)
  // --- Link build representations (one active per instance) ---
  NodeLinkMap m_nodeLinkMap; // mode B (multilayer) build rep
  std::vector<LinkTriple> m_linkBuffer; // mode A (first-order) build rep
  bool m_useMapBuild = false; // true => mode B
  // Multilayer layer networks are entered through the flat buffer (mode A), which is
  // far cheaper per link than the nested map, and turned into the map (mode B) only
  // when the expansion reads it (ensureMapBuild). Mode B summed each source's
  // out-weight in arrival order, so finalize keeps those sums for ensureMapBuild,
  // and the map comes out bit-identical to one built link by link.
  bool m_keepArrivalOutWeights = false;
  std::vector<double> m_arrivalOutWeights; // by node index, valid from finalize to ensureMapBuild
  bool m_linksFinalized = false;
  // --- Consumed representation (valid after finalizeLinks) ---
  std::vector<unsigned int> m_nodeIds; // ascending; index->id
  CsrLinks m_links;
  LinkTotals m_totals;
  std::map<unsigned int, double> m_outWeights;
  // The links in factored form. m_links is empty while this is set, and
  // the link counts and weight sums are those of the links it stands for.
  // Shared with the search, which reads the links from it instead of keeping its own copy
  // of each, also after the network has released its links.
#ifndef SWIG
  std::shared_ptr<ImplicitLinks> m_implicitLinks;
#endif
  bool m_haveNodeWeights = false;
  bool m_haveStateNodeWeights = false;
  bool m_haveFileInput = false;
  // Attributes
  IdMap<std::string> m_names;
  IdMap<PhysNode> m_physNodes;
  // Unique physical-id count, tracked independently of m_physNodes so the map
  // can be released once redundant (postProcessInputData, first-order input)
  // while numPhysicalNodes() stays correct.
  unsigned int m_numPhysicalNodesFound = 0;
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

  // Bipartite
  unsigned int m_bipartiteStartId = 0;

  // Multilayer
  std::set<unsigned int> m_layers;

public:
  StateNetwork() {}
  StateNetwork(Config config) : m_config(std::move(config)) {}
  virtual ~StateNetwork() = default;

  StateNetwork(const StateNetwork&) = delete;
  StateNetwork& operator=(const StateNetwork&) = delete;
  StateNetwork(StateNetwork&&) = delete;
  StateNetwork& operator=(StateNetwork&&) = delete;

  // Config
  void setConfig(const Config& config) { m_config = config; }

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
  void addLinks(const std::vector<unsigned int>& sourceIds, const std::vector<unsigned int>& targetIds, const std::vector<double>& weights);

  // Batch forms of the scalar setters above, for bindings that would otherwise
  // cross the language boundary once per node: each calls the scalar overload
  // with the same columns once per id, in order. Every column holds one value
  // per id.
  void addNodes(const std::vector<unsigned int>& ids);
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names);
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<double>& weights);
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names, const std::vector<double>& weights);
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds);
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names);
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<double>& weights);
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names, const std::vector<double>& weights);
  void addNames(const std::vector<unsigned int>& ids, const std::vector<std::string>& names);

  /**
   * Remove link
   * Note: It will not remove nodes if they become dangling
   */
  bool removeLink(unsigned int sourceId, unsigned int targetId);

  // Expand each undirected link to two opposite directed links
  bool undirectedToDirected();

  /**
   * Clear all network data and reset to default state.
   */
  virtual void clear();

  /**
   * Clear link data but keep node data.
   */
  virtual void clearLinks();

  /**
   * Clear node data but keep the names, when the links are cleared too.
   */
  void clearNodes();

  // Getters
  const NodeMap& nodes() const { return m_nodes; }
  unsigned int numNodes() const { return static_cast<unsigned int>(m_nodes.size()); }
  unsigned int numPhysicalNodes() const { return m_numPhysicalNodesFound; }
#ifndef SWIG
  // Mode B (multilayer) build representation, consumed only by the multilayer
  // expansion in Network. Hidden from the bindings: external callers read links
  // through getLinks()/getLinkResults(), which now serve the consumed CSR store.
  const NodeLinkMap& nodeLinkMap() const { return m_nodeLinkMap; }
  NodeLinkMap& nodeLinkMap() { return m_nodeLinkMap; }
#endif

#ifndef SWIG
  // --- CSR link storage access (internal; valid after finalize). Hidden from the
  // bindings: these expose CSR index mechanics, so external callers read links
  // through getLinks()/getLinkResults(), which serve the consumed CSR store. ---
  void finalizeLinks();
  // Reading the links builds them first, also through a const reference: the network is the
  // same before and after, and only held in another form. So the first read after an edit
  // must not run at the same time as another one.
  void ensureFinalized() const
  {
    if (!m_linksFinalized) const_cast<StateNetwork*>(this)->finalizeLinks();
  }
  unsigned int nodeId(unsigned int index) const { return m_nodeIds[index]; }
  unsigned int indexOfId(unsigned int id) const;
  unsigned int outDegree(unsigned int index) const
  {
    return m_implicitLinks ? m_implicitLinks->outDegree(index) : m_links.outDegree(index);
  }
  bool isDangling(unsigned int index) const
  {
    return m_implicitLinks ? !m_implicitLinks->hasLinks(index) : outDegree(index) == 0;
  }
  // fn(srcIndex, targetIndex, weight, flow) in (src,tgt) order
  template <typename Fn>
  void forEachLink(Fn&& fn) const
  {
    ensureFinalized();
    if (m_implicitLinks) {
      forEachImplicitLink(fn);
      return;
    }
    for (unsigned int s = 0; s < m_nodeIds.size(); ++s)
      for (unsigned int e = m_links.rowBegin(s); e < m_links.rowEnd(s); ++e)
        fn(s, m_links.target(e), m_links.weight(e), m_links.flow(e));
  }
  // Whether the links are kept in factored form (see ImplicitLinks)
  bool haveImplicitLinks() const { return m_implicitLinks != nullptr; }
  const ImplicitLinks& implicitLinks() const { return *m_implicitLinks; }
  // The links listed one by one, by node index. Empty for links in factored form.
  const CsrLinks& links() const { return m_links; }

  // --- What the flow calculation writes. It changes no nodes or links, only their flow. ---
  // fn(node, index), in id order
  template <typename Fn>
  void updateNodeFlow(Fn&& fn)
  {
    unsigned int index = 0;
    for (auto& node : m_nodes)
      fn(node.second, index++);
  }
  void setLinkFlow(std::size_t link, double flow) { m_links.flow(link) = flow; }
  // The scales that give the flow of links in factored form
  ImplicitLinks& implicitLinksToScale() { return *m_implicitLinks; }
  void setFlowConvergence(const FlowConvergence& convergence) { m_flowConvergence = convergence; }

  std::shared_ptr<const ImplicitLinks> sharedImplicitLinks() const { return m_implicitLinks; }
  // Replace the factored form by the links it stands for, as links of their own.
  // Everything that edits links or reads them through the CSR arrays calls this first.
  void materializeImplicitLinks();
  // The sum of the flow on all links
  double sumLinkFlow() const;
  // Duplicate links are summed on input only when they have the same direction, so a link
  // a b and its opposite link b a are two links of the stored network. A run with the
  // undirected coding calls this with true before its flow, to read them as one link; any
  // other run calls it with false and reads the links as entered (#1366).
  void useUndirectedLinkView(bool undirected);
#endif

  // Mode A (first-order and the main multilayer network) defers dedup to
  // finalizeLinks(), so these counts are only valid afterwards -- ensure it. An
  // early read (e.g. an in-memory numLinks() before the multilayer expansion
  // populates the main network) just finalizes early; the next addLink re-opens
  // the buffer via reopenLinks(). Mode B (the
  // transient per-layer networks) keeps the counts eager and must NOT finalize:
  // those networks are read through nodeLinkMap()/outWeights() and discarded,
  // never consumed as CSR. The ensureFinalized() call is guarded so SWIG never
  // parses a reference to the hidden method (the compiled library the wrapper
  // calls still lazy-finalizes).
  unsigned int numAggregatedLinks() const
  {
#ifndef SWIG
    if (!m_useMapBuild) ensureFinalized();
#endif
    return m_totals.numAggregatedLinks;
  }
  unsigned int numLinks() const
  {
#ifndef SWIG
    if (!m_useMapBuild) ensureFinalized();
#endif
    return m_totals.numLinks;
  }
  double sumLinkWeight() const { return m_totals.sumLinkWeight; }
  // Finalizes like numLinks(): parallel self-links are only merged in the CSR build,
  // so sumDegree() must not see a count from before it, whichever operand runs first.
  unsigned int numSelfLinks() const
  {
#ifndef SWIG
    if (!m_useMapBuild) ensureFinalized();
#endif
    return m_totals.numSelfLinks;
  }
  double sumSelfLinkWeight() const { return m_totals.sumSelfLinkWeight; }
  // Use convention of counting self-links only once, treating them as directed
  double sumWeightedDegree() const { return 2 * sumLinkWeight() - sumSelfLinkWeight(); }
  unsigned int sumDegree() const { return 2 * numLinks() - numSelfLinks(); }
  std::map<unsigned int, double>& outWeights()
  {
#ifndef SWIG
    deriveOutWeightsIfNeeded(); // mode A derives it lazily; mode B keeps it eager
#endif
    return m_outWeights;
  }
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
  //! Whether the iteration was slow enough to be accelerated (#1353).
  bool flowAccelerated() const { return m_flowConvergence.acceleratedIterations > 0; }
  //! How many of the iterations were accelerated. Fewer than all of the slow ones when
  //! acceleration did not pay for its cost and the iteration went on without it (#1478).
  unsigned int flowAcceleratedIterations() const { return m_flowConvergence.acceleratedIterations; }

  bool haveNodeWeights() const { return m_haveNodeWeights; }
  bool haveStateNodeWeights() const { return m_haveStateNodeWeights; }
  bool haveFileInput() const { return m_haveFileInput; }

  virtual const std::map<unsigned int, std::vector<int>>& metaData() const = 0;

  bool haveDirectedInput() const { return m_haveDirectedInput; }
  bool haveMemoryInput() const { return m_haveMemoryInput; }
  bool higherOrderInputMethodCalled() const { return m_higherOrderInputMethodCalled; }
  // Bipartite
  bool isBipartite() const { return m_bipartiteStartId > 0; }
  unsigned int bipartiteStartId() const { return m_bipartiteStartId; }
  void setBipartiteStartId(unsigned int value) { m_bipartiteStartId = value; }
  // Multilayer
#ifndef SWIG
  unsigned int numLayers() const { return static_cast<unsigned int>(m_layers.size()); }
  const std::set<unsigned int>& layers() const { return m_layers; }
#endif

  /**
   * Write state network to file.
   */
  void writeStateNetwork(const std::string& filename) const;

  /**
   * Write state network as first-order Pajek network, where
   * state nodes are treated as physical nodes.
   * For a non-memory input, the state nodes are equivalent to
   * physical nodes.
   */
  void writePajekNetwork(const std::string& filename, bool printFlow = false) const;

protected:
#ifndef SWIG
  template <typename Fn>
  void forEachImplicitLink(Fn&& fn) const
  {
    const ImplicitLinks& links = *m_implicitLinks;
    const unsigned int numNodes = links.numNodes();
    for (unsigned int s = 0; s < numNodes; ++s) {
      links.forEachLinkFrom(s, [&](unsigned int t, double weight, double flow) { fn(s, t, weight, flow); });
    }
  }
#endif

  std::pair<NodeMap::iterator, bool> addStateNodeWithAutogeneratedId(unsigned int physId);

  std::pair<NodeMap::iterator, bool> addStateNodeWithDeterministicId(unsigned int physId, unsigned int layerId, unsigned int numLayersLog2);

  // Build the links as consumed, from what they were entered into
  void buildLinksFromMap();
  void buildLinksFromBuffer();
  void buildImplicitLinks();
  std::vector<unsigned int> sortedNodeIds() const;
  // Take finalized links back to what they are built from, as entered, so that nodes and
  // links can be added or removed. Every such change calls this first: built links hold each
  // node by its index among the nodes there were, and their totals can be those of a view.
  void reopenLinks();
  void moveLinksToBuffer();
  // Mode B eager aggregation into the nested map (the pre-CSR build path).
  bool addLinkToMap(unsigned int sourceId, unsigned int targetId, double weight);
  void addNodeIfNew(unsigned int id);
  void addPhysicalNodeIfNew(unsigned int physId);
  // Materialize the nested map from CSR so map-based mutation APIs work on a
  // mode-A network (no-op in map-build mode).
  void ensureMapBuild();
  // Lazily fill m_outWeights from CSR for mode-A networks when outWeights() is read.
  void deriveOutWeightsIfNeeded();
};

} // namespace infomap

#endif // STATE_NETWORK_H_
