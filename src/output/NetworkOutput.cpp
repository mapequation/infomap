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
#include "../network/Network.h"

#include <algorithm>
#include <stdexcept>

namespace infomap {

namespace {

  void writeVersionAndFlags(std::ostream& out, const Config& config)
  {
    out << "# v" << INFOMAP_VERSION << "\n"
        << "# ./Infomap " << config.parsedString << "\n";
  }

} // namespace

void writeStateNetwork(const Network& network, const Config& config, const std::string& filename)
{
  if (filename.empty())
    throw std::runtime_error("writeStateNetwork called with empty filename");

  SafeOutFile outFile(filename, std::ios_base::out, config.overwriteOutput());

  writeVersionAndFlags(outFile, config);

  const auto& names = network.physicalNames();
  if (!names.empty()) {
    outFile << "*Vertices\n";
    for (const auto& name : names)
      outFile << name.first << " \"" << name.second << "\"\n";
  }

  const auto& nodes = network.nodes();
  // Only when they say something, as most networks have no node weights
  const bool writesWeights = network.haveStateNodeWeights() || std::any_of(nodes.begin(), nodes.end(), [](const auto& node) { return node.second.weight != 1.0; });

  outFile << "*States\n";
  outFile << (writesWeights ? "# stateId physicalId [name] weight\n" : "# stateId physicalId\n");
  RowBuffer rows(outFile);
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

  rows << "*Links\n";
  network.forEachLink([&](unsigned int s, unsigned int t, double weight, double) {
    rows << network.nodeId(s) << " " << network.nodeId(t) << " " << weight << "\n";
  });
  // They tell what the target remembers
  network.forEachMemoryLink([&](unsigned int s, unsigned int t) {
    rows << network.nodeId(s) << " " << network.nodeId(t) << " 0\n";
  });
  rows.flush();
  outFile.commit();
}

void writePajekNetwork(const Network& network, const Config& config, const std::string& filename, bool printFlow)
{
  if (filename.empty())
    throw std::runtime_error("writePajekNetwork called with empty filename");

  SafeOutFile outFile(filename, std::ios_base::out, config.overwriteOutput());

  writeVersionAndFlags(outFile, config);
  if (network.haveMemoryInput())
    outFile << "# State network as physical network\n";

  outFile << "*Vertices\n";
  outFile << "#id name " << (printFlow ? "flow" : "weight") << "\n";
  RowBuffer rows(outFile);
  for (const auto& nodeIt : network.nodes()) {
    const auto& node = nodeIt.second;
    rows << node.id << " \"";
    // Name, default to id
    const auto* name = network.haveMemoryInput() ? nullptr : network.findName(node.id);
    if (name != nullptr)
      rows << *name;
    else
      rows << node.id;
    rows << "\" " << (printFlow ? node.flow : node.weight) << "\n";
  }

  rows << (config.printAsUndirected() ? "*Edges" : "*Arcs") << "\n";
  rows << "#source target " << (printFlow ? "flow" : "weight") << "\n";
  const auto writeLink = [&](unsigned int s, unsigned int t, double value) {
    rows << network.nodeId(s) << " " << network.nodeId(t) << " " << value << "\n";
  };
  if (printFlow)
    network.forEachLinkFlow(writeLink);
  else
    network.forEachLink([&](unsigned int s, unsigned int t, double weight, double) { writeLink(s, t, weight); });
  rows.flush();
  outFile.commit();
}

} // namespace infomap
