/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOMAP_H_
#define INFOMAP_H_

#include "network/NetworkColumns.h"
#include "run/InfomapBase.h"
#include "run/ResultTables.h"
#include "config/Config.h"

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
#ifndef SWIGR
  InfomapWrapper(const std::string& flags, Network& network) : InfomapBase(flags, network) {}
#endif
  ~InfomapWrapper() override = default;

  // ===================================================
  // Wrapper methods
  // ===================================================

#ifndef SWIGPYTHON
  // Python builds the network itself, with the functions of Network
  void readInputData(std::string filename = "", bool accumulate = true) { m_network.readInputData(std::move(filename), accumulate); }

  bool removeLink(unsigned int sourceId, unsigned int targetId) { return m_network.removeLink(sourceId, targetId); }

  void addMetaData(unsigned int nodeId, int meta) { m_network.addMetaData(nodeId, meta); }

  void addNode(unsigned int id) { m_network.addNode(id); }
  void addNode(unsigned int id, std::string name) { m_network.addNode(id, std::move(name)); }
  void addNode(unsigned int id, double weight) { m_network.addNode(id, weight); }
  void addNode(unsigned int id, std::string name, double weight) { m_network.addNode(id, std::move(name), weight); }
  // The functions that take columns are in network/NetworkColumns.h
  void addNodes(const std::vector<unsigned int>& ids) { infomap::addNodes(m_network, ids); }
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names) { infomap::addNodes(m_network, ids, names); }
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<double>& weights) { infomap::addNodes(m_network, ids, weights); }
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names, const std::vector<double>& weights) { infomap::addNodes(m_network, ids, names, weights); }

  void addName(unsigned int id, const std::string& name) { m_network.addName(id, name); }
  void addNames(const std::vector<unsigned int>& ids, const std::vector<std::string>& names) { infomap::addNames(m_network, ids, names); }
  void addPhysicalNode(unsigned int id, const std::string& name = "") { m_network.addPhysicalNode(id, name); }
  void addStateNode(unsigned int id, unsigned int physId) { m_network.addStateNode(id, physId); }
  void addStateNode(unsigned int id, unsigned int physId, std::string name) { m_network.addStateNode(id, physId, std::move(name)); }
  void addStateNode(unsigned int id, unsigned int physId, double weight) { m_network.addStateNode(id, physId, weight); }
  void addStateNode(unsigned int id, unsigned int physId, std::string name, double weight) { m_network.addStateNode(id, physId, std::move(name), weight); }
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds) { infomap::addStateNodes(m_network, ids, physIds); }
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names) { infomap::addStateNodes(m_network, ids, physIds, names); }
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<double>& weights) { infomap::addStateNodes(m_network, ids, physIds, weights); }
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names, const std::vector<double>& weights) { infomap::addStateNodes(m_network, ids, physIds, names, weights); }

  void addLink(unsigned int sourceId, unsigned int targetId, double weight = 1.0) { m_network.addLink(sourceId, targetId, weight); }
  void addLink(unsigned int sourceId, unsigned int targetId, unsigned long weight) { m_network.addLink(sourceId, targetId, weight); }
  void addLinks(const std::vector<unsigned int>& sourceIds, const std::vector<unsigned int>& targetIds, const std::vector<double>& weights) { infomap::addLinks(m_network, sourceIds, targetIds, weights); }
  void addMultilayerLink(unsigned int layer1, unsigned int n1, unsigned int layer2, unsigned int n2, double weight = 1.0) { m_network.addMultilayerLink(layer1, n1, layer2, n2, weight); }
  void addMultilayerLinks(const std::vector<unsigned int>& sourceLayerIds,
                          const std::vector<unsigned int>& sourceNodeIds,
                          const std::vector<unsigned int>& targetLayerIds,
                          const std::vector<unsigned int>& targetNodeIds,
                          const std::vector<double>& weights) { infomap::addMultilayerLinks(m_network, sourceLayerIds, sourceNodeIds, targetLayerIds, targetNodeIds, weights); }
  void addMultilayerIntraLink(unsigned int layer, unsigned int n1, unsigned int n2, double weight) { m_network.addMultilayerIntraLink(layer, n1, n2, weight); }
  void addMultilayerIntraLinks(const std::vector<unsigned int>& layerIds,
                               const std::vector<unsigned int>& sourceNodeIds,
                               const std::vector<unsigned int>& targetNodeIds,
                               const std::vector<double>& weights) { infomap::addMultilayerIntraLinks(m_network, layerIds, sourceNodeIds, targetNodeIds, weights); }
  void addMultilayerInterLink(unsigned int layer1, unsigned int n, unsigned int layer2, double interWeight) { m_network.addMultilayerInterLink(layer1, n, layer2, interWeight); }
  void addMultilayerInterLinks(const std::vector<unsigned int>& sourceLayerIds,
                               const std::vector<unsigned int>& nodeIds,
                               const std::vector<unsigned int>& targetLayerIds,
                               const std::vector<double>& weights) { infomap::addMultilayerInterLinks(m_network, sourceLayerIds, nodeIds, targetLayerIds, weights); }

  void setBipartiteStartId(unsigned int startId) { m_network.setBipartiteStartId(startId); }
#endif

  // See provenanceJson() in output/Output.h: everything a caller needs to log or
  // reproduce this run, as one JSON string the bindings parse.
  std::string provenanceJson() const { return infomap::provenanceJson(getConfig(), m_run); }

  std::string getName(unsigned int id) const
  {
    const std::string* name = m_network.findName(id);
    return name ? *name : "";
  }

  std::map<unsigned int, std::string> getNames() const { return m_network.names(); }

  std::map<unsigned int, std::string> getStateNames() const { return stateNodeNames(m_network); }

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
