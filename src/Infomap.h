/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOMAP_H_
#define INFOMAP_H_

#include "run/InfomapBase.h"
#include "run/ResultTables.h"
#include "io/Config.h"

#include <string>
#include <utility>
#include <map>
#include <vector>
#include <stdexcept>

namespace infomap {

// Wrapper class for the Python API
struct InfomapWrapper : public InfomapBase {
public:
  InfomapWrapper() {}
  InfomapWrapper(const std::string& flags) : InfomapBase(flags) {}
  InfomapWrapper(const Config& conf) : InfomapBase(conf) {}
  ~InfomapWrapper() override = default;

  // ===================================================
  // Wrapper methods
  // ===================================================

  void readInputData(std::string filename = "", bool accumulate = true)
  {
    if (!accumulate)
      m_networkSource.clear();
    const bool hasName = !filename.empty();
    try {
      m_network.readInputData(std::move(filename), accumulate);
    } catch (...) {
      // The parser writes straight into the network, so some of a malformed file can be there
      m_networkSource.addOther();
      throw;
    }
    if (hasName)
      m_networkSource.addFile(m_network.inputIdentity());
    else
      m_networkSource.addOther();
  }

  // See provenanceJson() in io/Output.h: everything a caller needs to log or
  // reproduce this run, as one JSON string the bindings parse.
  std::string provenanceJson() const { return infomap::provenanceJson(getConfig(), m_run); }

#ifndef SWIG
  // Every function below that changes the network goes through this first. Not for the bindings,
  // which need not know.
  void noteInMemoryMutation() { m_networkSource.addOther(); }
#endif

  // Python's remove_link() and set_meta_data() come here and not straight to the
  // network, as the file does not describe a network that they have changed.
  bool removeLink(unsigned int sourceId, unsigned int targetId)
  {
    noteInMemoryMutation();
    return m_network.removeLink(sourceId, targetId);
  }

  void addMetaData(unsigned int nodeId, int meta)
  {
    noteInMemoryMutation();
    m_network.addMetaData(nodeId, meta);
  }

  void addNode(unsigned int id)
  {
    noteInMemoryMutation();
    m_network.addNode(id);
  }
  void addNode(unsigned int id, std::string name)
  {
    noteInMemoryMutation();
    m_network.addNode(id, std::move(name));
  }
  void addNode(unsigned int id, double weight)
  {
    noteInMemoryMutation();
    m_network.addNode(id, weight);
  }
  void addNode(unsigned int id, std::string name, double weight)
  {
    noteInMemoryMutation();
    m_network.addNode(id, std::move(name), weight);
  }
  // The batch setters (addNodes, addNames, addStateNodes) call the scalar
  // overload with the same columns once per id; see StateNetwork.
  void addNodes(const std::vector<unsigned int>& ids)
  {
    noteInMemoryMutation();
    m_network.addNodes(ids);
  }
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names)
  {
    noteInMemoryMutation();
    m_network.addNodes(ids, names);
  }
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<double>& weights)
  {
    noteInMemoryMutation();
    m_network.addNodes(ids, weights);
  }
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names, const std::vector<double>& weights)
  {
    noteInMemoryMutation();
    m_network.addNodes(ids, names, weights);
  }

  void addName(unsigned int id, const std::string& name)
  {
    noteInMemoryMutation();
    m_network.addName(id, name);
  }
  void addNames(const std::vector<unsigned int>& ids, const std::vector<std::string>& names)
  {
    noteInMemoryMutation();
    m_network.addNames(ids, names);
  }
  std::string getName(unsigned int id) const
  {
    const std::string* name = m_network.findName(id);
    return name ? *name : "";
  }

  std::map<unsigned int, std::string> getNames() const { return m_network.names(); }

  std::map<unsigned int, std::string> getStateNames() const { return stateNodeNames(m_network); }

  void addPhysicalNode(unsigned int id, const std::string& name = "")
  {
    noteInMemoryMutation();
    m_network.addPhysicalNode(id, name);
  }
  void addStateNode(unsigned int id, unsigned int physId)
  {
    noteInMemoryMutation();
    m_network.addStateNode(id, physId);
  }
  void addStateNode(unsigned int id, unsigned int physId, std::string name)
  {
    noteInMemoryMutation();
    m_network.addStateNode(id, physId, std::move(name));
  }
  void addStateNode(unsigned int id, unsigned int physId, double weight)
  {
    noteInMemoryMutation();
    m_network.addStateNode(id, physId, weight);
  }
  void addStateNode(unsigned int id, unsigned int physId, std::string name, double weight)
  {
    noteInMemoryMutation();
    m_network.addStateNode(id, physId, std::move(name), weight);
  }
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds)
  {
    noteInMemoryMutation();
    m_network.addStateNodes(ids, physIds);
  }
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names)
  {
    noteInMemoryMutation();
    m_network.addStateNodes(ids, physIds, names);
  }
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<double>& weights)
  {
    noteInMemoryMutation();
    m_network.addStateNodes(ids, physIds, weights);
  }
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names, const std::vector<double>& weights)
  {
    noteInMemoryMutation();
    m_network.addStateNodes(ids, physIds, names, weights);
  }

  void addLink(unsigned int sourceId, unsigned int targetId, double weight = 1.0)
  {
    noteInMemoryMutation();
    m_network.addLink(sourceId, targetId, weight);
  }
  void addLink(unsigned int sourceId, unsigned int targetId, unsigned long weight)
  {
    noteInMemoryMutation();
    m_network.addLink(sourceId, targetId, weight);
  }
  void addLinks(const std::vector<unsigned int>& sourceIds, const std::vector<unsigned int>& targetIds, const std::vector<double>& weights)
  {
    noteInMemoryMutation();
    m_network.addLinks(sourceIds, targetIds, weights);
  }
  void addMultilayerLink(unsigned int layer1, unsigned int n1, unsigned int layer2, unsigned int n2, double weight = 1.0)
  {
    noteInMemoryMutation();
    m_network.addMultilayerLink(layer1, n1, layer2, n2, weight);
  }
  void addMultilayerLinks(const std::vector<unsigned int>& sourceLayerIds,
                          const std::vector<unsigned int>& sourceNodeIds,
                          const std::vector<unsigned int>& targetLayerIds,
                          const std::vector<unsigned int>& targetNodeIds,
                          const std::vector<double>& weights)
  {
    noteInMemoryMutation();
    m_network.addMultilayerLinks(sourceLayerIds, sourceNodeIds, targetLayerIds, targetNodeIds, weights);
  }
  void addMultilayerIntraLink(unsigned int layer, unsigned int n1, unsigned int n2, double weight)
  {
    noteInMemoryMutation();
    m_network.addMultilayerIntraLink(layer, n1, n2, weight);
  }
  void addMultilayerIntraLinks(const std::vector<unsigned int>& layerIds,
                               const std::vector<unsigned int>& sourceNodeIds,
                               const std::vector<unsigned int>& targetNodeIds,
                               const std::vector<double>& weights)
  {
    noteInMemoryMutation();
    m_network.addMultilayerIntraLinks(layerIds, sourceNodeIds, targetNodeIds, weights);
  }
  void addMultilayerInterLink(unsigned int layer1, unsigned int n, unsigned int layer2, double interWeight)
  {
    noteInMemoryMutation();
    m_network.addMultilayerInterLink(layer1, n, layer2, interWeight);
  }
  void addMultilayerInterLinks(const std::vector<unsigned int>& sourceLayerIds,
                               const std::vector<unsigned int>& nodeIds,
                               const std::vector<unsigned int>& targetLayerIds,
                               const std::vector<double>& weights)
  {
    noteInMemoryMutation();
    m_network.addMultilayerInterLinks(sourceLayerIds, nodeIds, targetLayerIds, weights);
  }

  // Resolve a physical (layer_id, node_id) to the internally generated state id.
  // Argument order is layer-first, consistent with MultilayerNode and the
  // add_multilayer_* / setMultilayerInitialPartition APIs. The network must be
  // built first (state nodes are created on the fly). Throws std::out_of_range
  // if the combination is not present.
  unsigned int getMultilayerStateId(unsigned int layerId, unsigned int nodeId) const
  {
    const auto& map = m_network.layerNodeToStateId();
    auto layerIt = map.find(layerId);
    if (layerIt != map.end()) {
      auto nodeIt = layerIt->second.find(nodeId);
      if (nodeIt != layerIt->second.end())
        return nodeIt->second;
    }
    throw std::out_of_range("No state id for (layer " + std::to_string(layerId) + ", node " + std::to_string(nodeId) + "); build the multilayer network before requesting it");
  }

  void setBipartiteStartId(unsigned int startId) { m_network.setBipartiteStartId(startId); }

  std::map<std::pair<unsigned int, unsigned int>, double> getLinks(bool flow) const { return linkValues(m_network, flow); }

#ifndef SWIGPYTHON
  std::vector<LinkResult> getLinkResults() const { return linkTable(m_network); }
#endif

  std::map<unsigned int, unsigned int> getModules(int level = 1, bool states = false) { return modulesByNode(result(), level, states); }

  ResultSummary getSummary() { return resultSummary(result()); }

  double getEffectiveNumModules(int level = 1) { return effectiveNumModules(result(), level); }

  NodeData getNodeData(int level = 1, bool states = false) { return nodeTable(result(), level, states); }

  using InfomapBase::codelength;
  using InfomapBase::getEntropyRate;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  using InfomapBase::getLossyDistortion;
  using InfomapBase::getLossyRate;
#endif
  using InfomapBase::getMultilevelModules;
  using InfomapBase::iterLeafNodes;
  using InfomapBase::iterTree;
  using InfomapBase::run;
};

} // namespace infomap

#endif // INFOMAP_H_
