/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef NETWORK_SINK_H_
#define NETWORK_SINK_H_

#include "StateNetwork.h"

#include <string>
#include <vector>

namespace infomap {
namespace input {

  struct ParsedVertex {
    unsigned int id = 0;
    bool hasName = true;
    std::string name;
    bool hasWeight = false;
    double weight = 1.0;
  };

  struct ParsedLink {
    unsigned int source = 0;
    unsigned int target = 0;
    double weight = 1.0;
  };

  struct ParsedStateNode {
    StateNetwork::StateNode node;
    bool hasWeight = false;
  };

  struct ParsedMultilayerLink {
    unsigned int sourceLayer = 0;
    unsigned int sourceNode = 0;
    unsigned int targetLayer = 0;
    unsigned int targetNode = 0;
    double weight = 1.0;
  };

  struct ParsedMultilayerIntraLink {
    unsigned int layer = 0;
    unsigned int sourceNode = 0;
    unsigned int targetNode = 0;
    double weight = 1.0;
  };

  struct ParsedMultilayerInterLink {
    unsigned int sourceLayer = 0;
    unsigned int node = 0;
    unsigned int targetLayer = 0;
    double weight = 1.0;
  };

  /**
   * Receives what a parser reads, one row at a time and in the order of the file. The parsers check
   * that each row can be read, and the sink decides what it means for the network.
   */
  class NetworkSink {
  public:
    NetworkSink() = default;
    NetworkSink(const NetworkSink&) = delete;
    NetworkSink& operator=(const NetworkSink&) = delete;
    virtual ~NetworkSink() = default;

    virtual void onPhysicalNode(const ParsedVertex& vertex) = 0;
    virtual void onStateNode(const ParsedStateNode& stateNode) = 0;
    virtual void onLink(const ParsedLink& link) = 0;
    virtual void onMultilayerLink(const ParsedMultilayerLink& link) = 0;
    virtual void onMultilayerIntraLink(const ParsedMultilayerIntraLink& link) = 0;
    virtual void onMultilayerInterLink(const ParsedMultilayerInterLink& link) = 0;

    // The nodes from this id on are of the second kind. Comes before the bipartite links.
    virtual void onBipartiteStart(unsigned int startId) = 0;
    // With the row that the link is from, for messages
    virtual void onBipartiteLink(const std::string& line, const ParsedLink& link) = 0;

    virtual void onMetaData(unsigned int nodeId, const std::vector<int>& metaData) = 0;
    // The modules of a node, from the top, to start the search from
    virtual void onInitialPartitionPath(unsigned int id, const std::vector<unsigned int>& path, bool stateLevel) = 0;
  };

} // namespace input
} // namespace infomap

#endif // NETWORK_SINK_H_
