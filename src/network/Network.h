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
#include "InitialPartition.h"
#include "InputFile.h"
#include "MultilayerExpansion.h"
#include "StateNetwork.h"

#include <limits>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

class Network : public StateNetwork {
private:
  Config m_config;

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
  // { layer -> { physId -> stateId }}
  std::map<unsigned int, std::map<unsigned int, unsigned int>> m_layerNodeToStateId;
  // The same map flattened into a hash table, which addMultilayerNode looks up for
  // every link endpoint: two std::map walks per endpoint dominated reading
  // multilayer input.
  std::unordered_map<unsigned long long, unsigned int> m_stateIdByLayerNode;
  static unsigned long long layerNodeKey(unsigned int layerId, unsigned int physicalId)
  {
    return static_cast<unsigned long long>(layerId) << 32 | physicalId;
  }
  unsigned int m_numInterLayerLinks = 0;
  unsigned int m_numIntraLayerLinks = 0;

  unsigned int m_multilayerStateIdBitShift = 0;

  // Meta data
  std::map<unsigned int, std::vector<int>> m_metaData;
  unsigned int m_numMetaDataColumns = 0;
  struct MetaData {
    std::map<unsigned int, std::vector<int>> records;
    unsigned int numColumns;
  };
  std::unique_ptr<MetaData> m_metaDataOfRun; // Null if the run has no file of its own

  // Embedded initial partition paths (from JSON nodes[].path / states[].path).
  // Hierarchical, reusing the same TreePaths model as a .tree cluster file.
  // Internal plumbing (JSON parser -> initTrialPartition); not a binding API.
  TreePaths m_initialPartitionPaths;

  InputIdentity m_inputIdentity;
  InputIdentity m_metaDataIdentity;
  // Whether the inter-layer links were simulated by relaxation, as they are for intra-layer
  // links given without inter-layer links. Only then are the relax rate and limits read.
  bool m_haveSimulatedInterLayerLinks = false;

public:
  Network() : Network(Config()) {}
  explicit Network(const Config& config) { setConfig(config); }
  explicit Network(const std::string& flags) : Network(Config(flags)) {}
  ~Network() override = default;

  Network(const Network&) = delete;
  Network& operator=(const Network&) = delete;
  Network(Network&&) = delete;
  Network& operator=(Network&&) = delete;

  void setConfig(const Config& config);
  const Config& config() const { return m_config; }

  // Which links are left out as they are added, and whether explicit multilayer links are refused
  struct InputSettings {
    double weightThreshold;
    bool noSelfLinks;
    bool regularized;
  };
  InputSettings inputSettings() const { return { m_weightThreshold, m_skipSelfLinks, m_config.regularized }; }
  void setInputSettings(const InputSettings& settings)
  {
    m_weightThreshold = settings.weightThreshold;
    m_skipSelfLinks = settings.noSelfLinks;
    m_config.regularized = settings.regularized;
  }

  void clear() override;

  /**
   * Parse network data from file and generate network
   * @param filename input network
   * @param accumulate add to possibly existing network data (default), else clear before.
   */
  virtual void readInputData(std::string filename = "", bool accumulate = true);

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
  virtual void readMetaData(const std::string& filename);

  // The same for one run only. The meta data that the network has is there again when it is forgotten.
  void readMetaDataOfRun(const std::string& filename);
  void forgetMetaDataOfRun();

  unsigned int numMetaDataColumns() const { return m_metaDataOfRun != nullptr ? m_metaDataOfRun->numColumns : m_numMetaDataColumns; }
  const std::map<unsigned int, std::vector<int>>& metaData() const override { return m_metaDataOfRun != nullptr ? m_metaDataOfRun->records : m_metaData; }

  void addInitialPartitionPath(unsigned int nodeId, const Path& path, TreeLeafIdType idType);
  const TreePaths& initialPartitionPaths() const { return m_initialPartitionPaths; }
  // The files the last readInputData() and readMetaData() read.
  const InputIdentity& inputIdentity() const { return m_inputIdentity; }
  const InputIdentity& metaDataIdentity() const { return m_metaDataIdentity; }
  bool haveSimulatedInterLayerLinks() const { return m_haveSimulatedInterLayerLinks; }

  bool isMultilayerNetwork() const { return !m_layerNodeToStateId.empty(); }
  const std::map<unsigned int, std::map<unsigned int, unsigned int>>& layerNodeToStateId() const { return m_layerNodeToStateId; }

  void postProcessInputData();
  void generateStateNetworkFromMultilayer();

  /**
   * Create state node corresponding to this multilayer node if not already exist
   * @return state node id
   */
  unsigned int addMultilayerNode(unsigned int layerId, unsigned int physicalId, double weight = 1.0);

  unsigned int addMultilayerNode(unsigned int stateId, unsigned int layerId, unsigned int physicalId, double weight);

  /**
   * As above, recording a name on the state node it creates. The multilayer
   * import paths in the bindings build their state nodes here rather than via
   * addStateNode, so a per-state name from the source graph comes in here. An already existing state node keeps its
   * name, as with addStateNode.
   */
  unsigned int addMultilayerNode(unsigned int stateId, unsigned int layerId, unsigned int physicalId, double weight, std::string name);

  void addMultilayerLink(unsigned int layer1, unsigned int n1, unsigned int layer2, unsigned int n2, double weight);
  void addMultilayerLink(unsigned int stateId1, unsigned int layer1, unsigned int n1, unsigned int stateId2, unsigned int layer2, unsigned int n2, double weight);

  /**
   * Create an intra-layer link
   */
  void addMultilayerIntraLink(unsigned int layer, unsigned int n1, unsigned int n2, double weight);

  /**
   * Create links between (layer1,n) and (layer2,m) for all m connected to n in layer 2.
   * The weight is distributed proportionally, when the multilayer network is expanded.
   */
  void addMultilayerInterLink(unsigned int layer1, unsigned int n, unsigned int layer2, double interWeight);

  void addMetaData(unsigned int nodeId, int meta);

  void addMetaData(unsigned int nodeId, const std::vector<int>& metaData);

private:
  // Let `read` add what is in a file, and return the identity of the file. What it adds does not
  // count as build calls to the source of the network, unless it fails.
  template <typename Read>
  InputIdentity readFile(Read read);

  const unsigned int* findMultilayerNode(unsigned int layerId, unsigned int physicalId) const;
  void startExpansionOver();
  unsigned int registerMultilayerNode(StateNode& stateNode, unsigned int layerId, unsigned int physicalId, double weight);

  void printSummary();
};

} // namespace infomap

#endif // NETWORK_H_
