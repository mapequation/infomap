/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "NetworkBuilder.h"
#include "InitialPartition.h"
#include "InputFile.h"
#include "Network.h"
#include "JsonNetworkInputParser.h"
#include "NetworkInputParser.h"
#include "NetworkSink.h"
#include "../utils/FileURI.h"
#include "../utils/format.h"

#include <stdexcept>
#include <vector>

namespace infomap {

namespace {

  // Adds what the parsers read to the network
  class NetworkIntake : public input::NetworkSink {
  public:
    explicit NetworkIntake(Network& network) : m_network(network) {}

    void onPhysicalNode(const input::ParsedVertex& vertex) override
    {
      if (vertex.hasWeight) {
        m_network.setHaveNodeWeights();
        m_network.addPhysicalNode(vertex.id, vertex.weight);
      } else {
        m_network.addPhysicalNode(vertex.id);
      }
      // A node without a name is written with its id. An empty name would replace it.
      if (vertex.hasName)
        m_network.addPhysicalNode(vertex.id, vertex.name);
    }

    void onStateNode(const input::ParsedStateNode& parsed) override
    {
      const auto& stateNode = parsed.node;
      m_network.setHaveHigherOrderInput();
      if (parsed.hasWeight) {
        m_network.setHaveStateNodeWeights();
      }
      m_network.addStateNode(stateNode);
      m_network.addPhysicalNode(stateNode.physicalId);
    }

    void onLink(const input::ParsedLink& link) override
    {
      m_network.addLink(link.source, link.target, link.weight);
    }

    void onMultilayerLink(const input::ParsedMultilayerLink& link) override
    {
      if (m_network.config().regularized) {
        throw std::runtime_error("Regularized multilayer flow requires *Intra/*Inter input; explicit *Multilayer input is not supported with --regularized.");
      }
      m_network.addMultilayerLink({ link.sourceLayer, link.sourceNode }, { link.targetLayer, link.targetNode }, link.weight);
    }

    void onMultilayerIntraLink(const input::ParsedMultilayerIntraLink& link) override
    {
      m_network.addMultilayerIntraLink(link.layer, link.sourceNode, link.targetNode, link.weight);
    }

    void onMultilayerInterLink(const input::ParsedMultilayerInterLink& link) override
    {
      m_network.addMultilayerInterLink({ link.sourceLayer, link.node }, link.targetLayer, link.weight);
    }

    void onBipartiteStart(unsigned int bipartiteStartId) override
    {
      m_network.setBipartiteStartId(bipartiteStartId);
    }

    void onBipartiteLink(const std::string& line, const input::ParsedLink& link) override
    {
      bool sourceIsFeature = link.source >= m_network.bipartiteStartId();
      bool targetIsFeature = link.target >= m_network.bipartiteStartId();
      if (sourceIsFeature == targetIsFeature) {
        throw std::runtime_error(fmt::format(FMT_STRING("Bipartite link '{}' must cross bipartite start id {}."), line, m_network.bipartiteStartId()));
      }
      m_network.addLink(link.source, link.target, link.weight);
    }

    void onMetaData(unsigned int nodeId, const std::vector<int>& metaData) override
    {
      m_network.addMetaData(nodeId, metaData);
    }

    void onInitialPartitionPath(unsigned int id, const std::vector<unsigned int>& path, bool stateLevel) override
    {
      m_network.addInitialPartitionPath(id, path, stateLevel ? TreeLeafIdType::state : TreeLeafIdType::physical);
    }

  private:
    Network& m_network;
  };

} // namespace

InputIdentity buildNetworkFromInput(Network& network, const std::string& filename)
{
  FileURI { filename };

  network.setHaveFileInput();
  NetworkIntake sink(network);
  const input::NetworkInputOptions options { network.config().isUndirectedClustering(), network.config().matchableMultilayerIds };
  InputFile file(filename);
  if (input::looksLikeJsonNetwork(file)) {
    input::parseJsonNetworkInput(file, sink, options);
  } else {
    input::parseNetworkInput(file, sink, options);
  }
  // Before the network is built: this is where a failed read is reported.
  auto identity = file.identity();
  network.postProcessInputData();
  return identity;
}

InputIdentity buildMetaDataFromInput(Network& network, const std::string& filename)
{
  NetworkIntake sink(network);
  InputFile file(filename);
  input::parseMetaDataInput(file, sink);
  return file.identity();
}

} // namespace infomap
