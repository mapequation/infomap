/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef STATE_NETWORK_H_
#define STATE_NETWORK_H_

#include "../io/Config.h"
#include <algorithm>
#include <deque>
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
  struct StateNode {
    unsigned int id = 0;
    unsigned int physicalId = 0;
    std::string name;
    unsigned int layerId = 0;
    double weight = 1.0;
    double flow = 0.0;
    double enterFlow = 0.0;
    double exitFlow = 0.0;
    double teleFlow = 0.0;
    double intraLayerTeleFlow = 0.0;
    double intraLayerTeleWeight = 0.0;

    StateNode(unsigned int id = 0) : id(id), physicalId(id) {}

    StateNode(unsigned int id, unsigned int physicalId) : id(id), physicalId(physicalId) {}

    StateNode(unsigned int id, unsigned int physicalId, std::string name) : id(id), physicalId(physicalId), name(std::move(name)) {}

    bool operator==(const StateNode& rhs) const { return id == rhs.id; }
    bool operator!=(const StateNode& rhs) const { return id != rhs.id; }
    bool operator<(const StateNode& rhs) const { return id < rhs.id; }
  };

  struct PhysNode {
    unsigned int physId = 0;
    double weight = 1.0;
    // Whether the weight was given, as in a *Vertices record. Only then does it
    // replace a weight already set on the state node (#1183).
    bool hasWeight = false;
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
  using NodeMap = std::map<unsigned int, StateNode>;
  // Links keyed by state id. StateNode keys were only ever compared by id
  // (and never updated past construction), so plain ids give the same
  // iteration order at a fraction of the per-link footprint.
  using OutLinkMap = std::map<unsigned int, LinkData>;
  using NodeLinkMap = std::map<unsigned int, OutLinkMap>;

  // Flat build buffer for first-order (mode A) link intake.
  struct LinkTriple {
    unsigned int source;
    unsigned int target;
    double weight;
  };

#ifndef SWIG
  // The links of a multilayer network with relaxation between layers, in factored
  // form. A state node relaxes to the neighbours its physical node has in every
  // layer, so listing those links takes the number of intra-layer links times the
  // number of layers, while all links from one state node share two factors: its
  // link to the target of an intra-layer link u -> t, where u is a state node of the
  // same physical node, has weight (relaxScale + intraScale) * weight(u -> t) if u is
  // the state node itself and relaxScale * weight(u -> t) otherwise. Its flow is the
  // same expression with the two flow scales. Only the intra-layer links are stored,
  // and forEachLink() lists the links they stand for.
  struct ImplicitLinks {
    // What Network enters, by state id. finalizeLinks() turns it into the arrays
    // below, as it turns the link buffer into the CSR arrays, and releases it.
    struct Build {
      struct NodeScale {
        unsigned int id;
        double intraScale;
        double relaxScale;
      };
      struct NodeGroup {
        unsigned int physId;
        unsigned int id;
      };
      std::vector<LinkTriple> intraLinks;
      std::vector<NodeScale> nodeScales;
      std::vector<NodeGroup> nodeGroups;
    };
    std::unique_ptr<Build> build;
    // The number of links the factored form stands for
    unsigned long long numLinks = 0;
    // Intra-layer links by source state node index, sorted by target index
    std::vector<unsigned int> offsets;
    std::vector<unsigned int> targets;
    std::vector<double> weights;
    // Per state node index
    std::vector<double> intraScale;
    std::vector<double> relaxScale;
    std::vector<double> intraFlowScale;
    std::vector<double> relaxFlowScale;
    // The state nodes of each physical node, by ascending index. A state node that
    // belongs to no layer is a group of its own.
    std::vector<unsigned int> groupOfNode;
    std::vector<unsigned int> groupOffsets;
    std::vector<unsigned int> groupNodes;
    // The summed weight and the number of each state node's intra-layer links, and of
    // those of all state nodes of its physical node. All links from a state node share
    // its two scales, so whatever sums their weights or their flows takes the scales
    // times these sums.
    std::vector<double> intraWeight;
    std::vector<double> groupWeight;
    std::vector<unsigned int> groupIntraDegree;
    // The intra-layer links of each physical node's state nodes together, sorted by
    // target index: the targets a state node relaxes to, in the order its links are listed
    std::vector<unsigned int> groupLinkOffsets;
    std::vector<unsigned int> groupLinkSources;
    std::vector<unsigned int> groupLinkTargets;
    std::vector<double> groupLinkWeights;
    // Intra-layer links by target state node index, sorted by source index
    std::vector<unsigned int> inOffsets;
    std::vector<unsigned int> inSources;
    std::vector<double> inWeights;

    // A link the factored form stands for, as seen from one of its ends
    struct Link {
      unsigned int node; // the other end
      double weight;
      double flow;
    };

    unsigned int numNodes() const { return static_cast<unsigned int>(groupOfNode.size()); }
    unsigned int numGroups() const { return static_cast<unsigned int>(groupOffsets.size()) - 1; }
    unsigned int intraDegree(unsigned int node) const { return offsets[node + 1] - offsets[node]; }
    bool hasLinks(unsigned int node) const { return intraScale[node] != 0.0 || relaxScale[node] != 0.0; }
    // The number of links from the state node that the factored form stands for
    unsigned int outDegree(unsigned int node) const
    {
      if (relaxScale[node] == 0.0)
        return intraScale[node] == 0.0 ? 0 : intraDegree(node);
      return groupIntraDegree[groupOfNode[node]];
    }
    // The sum over the links from the state node of what its two scales give each link
    double sumFrom(unsigned int node, double relax, double intra) const
    {
      return relax * groupWeight[groupOfNode[node]] + intra * intraWeight[node];
    }
    // The summed weight and the summed flow of the links from the state node
    double outWeight(unsigned int node) const { return sumFrom(node, relaxScale[node], intraScale[node]); }
    double outFlow(unsigned int node) const { return sumFrom(node, relaxFlowScale[node], intraFlowScale[node]); }
    // The weight of the link from the state node to itself, zero without one
    double selfLinkWeight(unsigned int node) const
    {
      const auto first = targets.begin() + offsets[node];
      const auto last = targets.begin() + offsets[node + 1];
      const auto self = std::lower_bound(first, last, node);
      return self != last && *self == node ? (relaxScale[node] + intraScale[node]) * weights[self - targets.begin()] : 0.0;
    }

    // Call fn(target, weight, flow) for each link from the state node, by ascending target
    template <typename Fn>
    void forEachLinkFrom(unsigned int s, Fn&& fn) const
    {
      const double relax = relaxScale[s];
      const double relaxFlow = relaxFlowScale[s];
      // Summed before scaling the weight, as the expansion to links of their own does
      const double own = relax + intraScale[s];
      const double ownFlow = relaxFlow + intraFlowScale[s];
      if (relax == 0.0) {
        // Without relaxation the state node follows the links of its own layer only
        if (own == 0.0)
          return;
        for (unsigned int e = offsets[s]; e < offsets[s + 1]; ++e)
          fn(targets[e], own * weights[e], ownFlow * weights[e]);
        return;
      }
      const unsigned int group = groupOfNode[s];
      for (unsigned int e = groupLinkOffsets[group]; e < groupLinkOffsets[group + 1]; ++e) {
        if (groupLinkSources[e] == s)
          fn(groupLinkTargets[e], own * groupLinkWeights[e], ownFlow * groupLinkWeights[e]);
        else
          fn(groupLinkTargets[e], relax * groupLinkWeights[e], relaxFlow * groupLinkWeights[e]);
      }
    }

    // Call fn(target, weight, flow) for each link from the state node to its own layer,
    // by ascending target. Those are its intra-layer links: the links it relaxes to end
    // in the other layers of its physical node.
    template <typename Fn>
    void forEachLayerLinkFrom(unsigned int s, Fn&& fn) const
    {
      const double own = relaxScale[s] + intraScale[s];
      const double ownFlow = relaxFlowScale[s] + intraFlowScale[s];
      if (own == 0.0)
        return;
      for (unsigned int e = offsets[s]; e < offsets[s + 1]; ++e)
        fn(targets[e], own * weights[e], ownFlow * weights[e]);
    }

    // Call fn(source, weight, flow) for each link to the state node from its own layer,
    // by ascending source
    template <typename Fn>
    void forEachLayerLinkTo(unsigned int t, Fn&& fn) const
    {
      for (unsigned int e = inOffsets[t]; e < inOffsets[t + 1]; ++e) {
        const unsigned int u = inSources[e];
        if (hasLinks(u))
          fn(u, (relaxScale[u] + intraScale[u]) * inWeights[e], (relaxFlowScale[u] + intraFlowScale[u]) * inWeights[e]);
      }
    }

    // Call fn(source, weight, flow) for each link to the state node, by ascending source.
    // An intra-layer link u -> t carries a link to t from u and from every state node
    // of u's physical node that relaxes. row is scratch space.
    template <typename Fn>
    void forEachLinkTo(unsigned int t, std::vector<Link>& row, Fn&& fn) const
    {
      // Room for every state node of the physical nodes with a link to t
      std::size_t maxLinks = 0;
      for (unsigned int e = inOffsets[t]; e < inOffsets[t + 1]; ++e) {
        const unsigned int group = groupOfNode[inSources[e]];
        maxLinks += groupOffsets[group + 1] - groupOffsets[group];
      }
      if (row.size() < maxLinks)
        row.resize(maxLinks);
      Link* const first = row.data();
      Link* last = first;
      for (unsigned int e = inOffsets[t]; e < inOffsets[t + 1]; ++e) {
        const unsigned int u = inSources[e];
        const double weight = inWeights[e];
        if (hasLinks(u))
          *last++ = { u, (relaxScale[u] + intraScale[u]) * weight, (relaxFlowScale[u] + intraFlowScale[u]) * weight };
        const unsigned int group = groupOfNode[u];
        for (unsigned int i = groupOffsets[group]; i < groupOffsets[group + 1]; ++i) {
          const unsigned int s = groupNodes[i];
          if (s != u && relaxScale[s] != 0.0)
            *last++ = { s, relaxScale[s] * weight, relaxFlowScale[s] * weight };
        }
      }
      // The state nodes of different physical nodes are different, so no source repeats
      std::sort(first, last, [](const Link& a, const Link& b) { return a.node < b.node; });
      for (const Link* link = first; link != last; ++link)
        fn(link->node, link->weight, link->flow);
    }
  };
#endif

protected:
  friend class FlowCalculator;
  // Config
  Config m_config;
  // Network
  bool m_haveDirectedInput = false;
  bool m_haveMemoryInput = false;
  bool m_higherOrderInputMethodCalled = false;
  NodeMap m_nodes; // Nodes indexed by state id (equal physical id for first-order networks)
  // --- Link build representations (one active per instance) ---
  NodeLinkMap m_nodeLinkMap; // mode B (multilayer) build rep
  mutable std::vector<LinkTriple> m_linkBuffer; // mode A (first-order) build rep
  bool m_useMapBuild = false; // true => mode B
  // Multilayer layer networks are entered through the flat buffer (mode A), which is
  // far cheaper per link than the nested map, and turned into the map (mode B) only
  // when the expansion reads it (ensureMapBuild). Mode B summed each source's
  // out-weight in arrival order, so finalize keeps those sums for ensureMapBuild,
  // and the map comes out bit-identical to one built link by link.
  bool m_keepArrivalOutWeights = false;
  std::vector<double> m_arrivalOutWeights; // by node index, valid from finalize to ensureMapBuild
  mutable bool m_linksFinalized = false;
  mutable unsigned int m_rawLinkCount = 0; // pre-aggregation occurrences (mode A)
  // --- Consumed CSR representation (valid after finalizeLinks) ---
  mutable std::vector<unsigned int> m_nodeIds; // sorted unique ids; index->id
  mutable std::vector<unsigned int> m_linkOffsets; // size numNodes+1
  mutable std::vector<unsigned int> m_linkTargets; // dense target indices
  mutable std::vector<double> m_linkWeights;
  mutable std::vector<double> m_linkFlows;
  unsigned int m_numStateNodesFound = 0;
  unsigned int m_numLinks = 0;
  double m_sumLinkWeight = 0.0;
  unsigned int m_numSelfLinksFound = 0;
  // Distinct self-links after aggregation, like m_numLinks, so that sumDegree()
  // compares like with like. m_numSelfLinksFound counts every occurrence.
  unsigned int m_numSelfLinks = 0;
  double m_sumSelfLinkWeight = 0.0;
  unsigned int m_numAggregatedLinks = 0;
  double m_totalLinkWeightAdded = 0.0;
  unsigned int m_numLinksIgnoredByWeightThreshold = 0;
  double m_totalLinkWeightIgnored = 0.0;
  std::map<unsigned int, double> m_outWeights;
  // While the CSR arrays hold the undirected view, which sums each link a b and its opposite
  // link b a into one link at the lower source index (#1366), the dropped half of each such
  // pair is set aside here: its source and target index and weight, and the weight as entered
  // of the opposite link it is summed into. Empty without that view.
  struct DroppedOppositeLink {
    unsigned int source;
    unsigned int target;
    double weight;
    double oppositeWeight;
  };
  bool m_haveUndirectedLinkView = false;
  std::deque<DroppedOppositeLink> m_droppedOppositeLinks;
  // The links in factored form. The CSR arrays above are empty while this is set, and
  // the link counts and weight sums are those of the links it stands for.
  // Shared with the search, which reads the links from it instead of keeping its own copy
  // of each, also after the network has released its links.
#ifndef SWIG
  std::shared_ptr<ImplicitLinks> m_implicitLinks;
#endif
  unsigned int m_enteredNumLinks = 0;
  unsigned int m_enteredNumAggregatedLinks = 0;
  bool m_haveNodeWeights = false;
  bool m_haveStateNodeWeights = false;
  bool m_haveFileInput = false;
  // Attributes
  std::map<unsigned int, std::string> m_names;
  std::map<unsigned int, PhysNode> m_physNodes;
  // Unique physical-id count, tracked independently of m_physNodes so the map
  // can be released once redundant (postProcessInputData, first-order input)
  // while numPhysicalNodes() stays correct.
  unsigned int m_numPhysicalNodesFound = 0;
  // Bit i set => id i is already in m_nodes (m_physNodes). Lets addLink skip the
  // lookup (an O(log n) walk of a std::map, which dominated reading a network)
  // for ids it has seen before. A clear bit says nothing: ids too large for the
  // bitmap are looked up in the map as before.
  struct KnownIds {
    std::vector<bool> bits;
    bool contains(unsigned int id) const { return id < bits.size() && bits[id]; }
    void insert(unsigned int id, std::size_t numKnown);
    void clear() { std::vector<bool>().swap(bits); }
  };
  KnownIds m_knownNodeIds;
  KnownIds m_knownPhysIds;

  // Flow calculation outcome. Written by FlowCalculator, which is a friend, so the
  // power iteration's result outlives the calculator and can reach the run reports --
  // it used to exist only as a console line, invisible to every automated consumer
  // (#899).
  bool m_haveFlowConvergence = false;
  bool m_flowConverged = true;
  unsigned int m_flowIterations = 0;
  double m_flowError = 0.0;
  double m_flowRate = std::numeric_limits<double>::quiet_NaN();
  unsigned int m_flowAcceleratedIterations = 0;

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
  std::pair<std::map<unsigned int, std::string>::iterator, bool> addName(unsigned int id, const std::string&);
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

  // Getters
  const NodeMap& nodes() const { return m_nodes; }
  unsigned int numNodes() const { return m_nodes.size(); }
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
  void ensureFinalized() const
  {
    if (!m_linksFinalized) const_cast<StateNetwork*>(this)->finalizeLinks();
  }
  unsigned int nodeId(unsigned int index) const { return m_nodeIds[index]; }
  unsigned int indexOfId(unsigned int id) const;
  unsigned int outDegree(unsigned int index) const
  {
    return m_implicitLinks ? m_implicitLinks->outDegree(index) : m_linkOffsets[index + 1] - m_linkOffsets[index];
  }
  bool isDangling(unsigned int index) const
  {
    return m_implicitLinks ? !m_implicitLinks->hasLinks(index) : outDegree(index) == 0;
  }
  // fn(srcIndex, targetIndex, weight, double& flow) in (src,tgt) order. flow is
  // writable (CSR arrays are mutable) so FlowCalculator can write flow back.
  // Links in factored form are listed with their flow, which is not stored per link:
  // writing to it there changes nothing.
  template <typename Fn>
  void forEachLink(Fn&& fn) const
  {
    ensureFinalized();
    if (m_implicitLinks) {
      forEachImplicitLink(fn);
      return;
    }
    for (unsigned int s = 0; s < m_nodeIds.size(); ++s)
      for (unsigned int e = m_linkOffsets[s]; e < m_linkOffsets[s + 1]; ++e)
        fn(s, m_linkTargets[e], m_linkWeights[e], m_linkFlows[e]);
  }
  // Whether the links are kept in factored form (see ImplicitLinks)
  bool haveImplicitLinks() const { return m_implicitLinks != nullptr; }
  const ImplicitLinks& implicitLinks() const { return *m_implicitLinks; }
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
  // the buffer via definalize(). Mode B (the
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
    return m_numAggregatedLinks;
  }
  unsigned int numLinks() const
  {
#ifndef SWIG
    if (!m_useMapBuild) ensureFinalized();
#endif
    return m_numLinks;
  }
  double sumLinkWeight() const { return m_sumLinkWeight; }
  // Finalizes like numLinks(): parallel self-links are only merged in the CSR build,
  // so sumDegree() must not see a count from before it, whichever operand runs first.
  unsigned int numSelfLinks() const
  {
#ifndef SWIG
    if (!m_useMapBuild) ensureFinalized();
#endif
    return m_numSelfLinks;
  }
  double sumSelfLinkWeight() const { return m_sumSelfLinkWeight; }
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
  std::map<unsigned int, std::string>& names() { return m_names; }
  const std::map<unsigned int, std::string>& names() const { return m_names; }
  //! Whether a power iteration ran and recorded its outcome.
  bool haveFlowConvergence() const { return m_haveFlowConvergence; }
  //! Whether the power iteration's final error is within the flow tolerance. True also
  //! when tolerance is reached on the last allowed iteration, and when no iteration ran.
  bool flowConverged() const { return m_flowConverged; }
  unsigned int flowIterations() const { return m_flowIterations; }
  double flowError() const { return m_flowError; }
  //! The plain power iteration's change shrank by this factor per step, before any
  //! acceleration: an estimate of the walk's second-largest eigenvalue, so how slowly it
  //! mixes. NaN if no step was measured.
  double flowRate() const { return m_flowRate; }
  //! Whether the iteration was slow enough to be accelerated (#1353).
  bool flowAccelerated() const { return m_flowAcceleratedIterations > 0; }
  //! How many of the iterations were accelerated. Fewer than all of the slow ones when
  //! acceleration did not pay for its cost and the iteration went on without it (#1478).
  unsigned int flowAcceleratedIterations() const { return m_flowAcceleratedIterations; }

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
  unsigned int numLayers() const { return m_layers.size(); }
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

  // Build the consumed CSR arrays. Mode B (multilayer): from the already-sorted,
  // already-aggregated m_nodeLinkMap. Mode A (first-order): from m_linkBuffer.
  void buildCsrFromMap();
  void buildCsrFromBuffer();
  // Build the arrays of the factored form from what Network entered
  void buildImplicitLinks();
  // Mode B eager aggregation into the nested map (the pre-CSR build path).
  bool addLinkToMap(unsigned int sourceId, unsigned int targetId, double weight);
  void addNodeIfNew(unsigned int id);
  void addPhysicalNodeIfNew(unsigned int physId);
  // Materialize the nested map from CSR so map-based mutation APIs work on a
  // mode-A network (no-op in map-build mode).
  void ensureMapBuild();
  // Lazily fill m_outWeights from CSR for mode-A networks when outWeights() is read.
  void deriveOutWeightsIfNeeded();
  // Move CSR rows back into the flat buffer so a finalized network can keep
  // building (mode A accumulate / addLink-after-run).
  void definalize();
  // Put the CSR as entered back in place of the undirected view, if there is one.
  void restoreEnteredLinks();
};

} // namespace infomap

#endif // STATE_NETWORK_H_
