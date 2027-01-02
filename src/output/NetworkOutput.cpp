/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "NetworkOutput.h"
#include "../config/Config.h"
#include "../utils/RowBuffer.h"
#include "../utils/SafeFile.h"
#include "../version.h"
#include "../flow/NetworkFlow.h"
#include "../network/Network.h"

#include <algorithm>
#include <cstddef>
#include <ostream>
#include <stdexcept>

namespace infomap {

namespace {

  void writeVersionAndFlags(std::ostream& out, const Config& config)
  {
    out << "# v" << INFOMAP_VERSION << "\n"
        << "# ./Infomap " << config.parsedString << "\n";
  }

  void writePhysicalNames(std::ostream& out, const Network& network)
  {
    const auto& names = network.physicalNames();
    if (names.empty())
      return;
    out << "*Vertices\n";
    for (const auto& name : names)
      out << name.first << " \"" << name.second << "\"\n";
  }

  void writeStates(RowBuffer& rows, const Network& network)
  {
    const auto& nodes = network.nodes();
    // Only when they say something, as most networks have no node weights
    const bool writesWeights = network.haveStateNodeWeights() || std::any_of(nodes.begin(), nodes.end(), [](const auto& node) { return node.second.weight != 1.0; });

    rows << "*States\n";
    rows << (writesWeights ? "# stateId physicalId [name] weight\n" : "# stateId physicalId\n");
    for (const auto& nodeIt : nodes) {
      const auto& node = nodeIt.second;
      rows << node.id << " " << node.physicalId;
      // Optional name
      if (!node.name.empty())
        rows << " \"" << node.name.str() << "\"";
      if (writesWeights)
        rows << " " << node.weight;
      rows << "\n";
    }
  }

  // With the flow of each node if there is any, and otherwise its weight
  void writeVertices(RowBuffer& rows, const Network& network, const NetworkFlow* flow)
  {
    rows << "*Vertices\n";
    rows << "#id name " << (flow != nullptr ? "flow" : "weight") << "\n";
    std::size_t index = 0;
    for (const auto& nodeIt : network.nodes()) {
      const auto& node = nodeIt.second;
      rows << node.id << " \"";
      // Name, default to id
      const auto* name = network.haveMemoryInput() ? nullptr : network.findName(node.id);
      if (name != nullptr)
        rows << *name;
      else
        rows << node.id;
      rows << "\" " << (flow != nullptr ? flow->node(index).flow : node.weight) << "\n";
      ++index;
    }
  }

  // With the flow on each link if there is any, and otherwise its weight
  void writeLinks(RowBuffer& rows, const Network& network, const NetworkFlow* flow)
  {
    const auto writeLink = [&](unsigned int s, unsigned int t, double value) {
      rows << network.nodeId(s) << " " << network.nodeId(t) << " " << value << "\n";
    };
    if (flow != nullptr)
      flow->forEachLinkFlow(network, writeLink);
    else
      network.forEachLink(writeLink);
  }

} // namespace

void writeStateNetwork(const Network& network, const Config& config, const std::string& filename)
{
  if (filename.empty())
    throw std::runtime_error("writeStateNetwork called with empty filename");

  SafeOutFile outFile(filename, std::ios_base::out, config.overwriteOutput());
  writeVersionAndFlags(outFile, config);
  writePhysicalNames(outFile, network);
  RowBuffer rows(outFile);
  writeStates(rows, network);
  rows << "*Links\n";
  writeLinks(rows, network, nullptr);
  rows.flush();
  outFile.commit();
}

void writePajekNetwork(const Network& network, const Config& config, const std::string& filename, const NetworkFlow* flow)
{
  if (filename.empty())
    throw std::runtime_error("writePajekNetwork called with empty filename");

  SafeOutFile outFile(filename, std::ios_base::out, config.overwriteOutput());
  writeVersionAndFlags(outFile, config);
  if (network.haveMemoryInput())
    outFile << "# State network as physical network\n";
  RowBuffer rows(outFile);
  writeVertices(rows, network, flow);
  rows << (config.printAsUndirected() ? "*Edges" : "*Arcs") << "\n";
  rows << "#source target " << (flow != nullptr ? "flow" : "weight") << "\n";
  writeLinks(rows, network, flow);
  rows.flush();
  outFile.commit();
}

} // namespace infomap
