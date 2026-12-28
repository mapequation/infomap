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

#include <stdexcept>

namespace infomap {

namespace {

  void writeVersionAndFlags(std::ostream& out, const Network& network)
  {
    out << "# v" << INFOMAP_VERSION << "\n"
        << "# ./Infomap " << network.config().parsedString << "\n";
  }

} // namespace

void writeStateNetwork(const Network& network, const std::string& filename)
{
  if (filename.empty())
    throw std::runtime_error("writeStateNetwork called with empty filename");

  SafeOutFile outFile(filename, std::ios_base::out, network.config().overwriteOutput());

  writeVersionAndFlags(outFile, network);

  const auto& names = network.physicalNames();
  if (!names.empty()) {
    outFile << "*Vertices\n";
    for (const auto& name : names)
      outFile << name.first << " \"" << name.second << "\"\n";
  }

  outFile << "*States\n";
  outFile << "# stateId physicalId\n";
  RowBuffer rows(outFile);
  for (const auto& nodeIt : network.nodes()) {
    const auto& node = nodeIt.second;
    rows << node.id << " " << node.physicalId;
    // Optional name
    if (!node.name.empty())
      rows << " \"" << node.name.str() << "\"";
    rows << "\n";
  }

  rows << "*Links\n";
  network.forEachLink([&](unsigned int s, unsigned int t, double weight, double) {
    rows << network.nodeId(s) << " " << network.nodeId(t) << " " << weight << "\n";
  });
  rows.flush();
  outFile.commit();
}

void writePajekNetwork(const Network& network, const std::string& filename, bool printFlow)
{
  if (filename.empty())
    throw std::runtime_error("writePajekNetwork called with empty filename");

  SafeOutFile outFile(filename, std::ios_base::out, network.config().overwriteOutput());

  writeVersionAndFlags(outFile, network);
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

  // Links that the expansion of layers lists in both directions are not undirected
  const bool isUndirected = network.config().printAsUndirected() && !network.haveDirectedInput();
  rows << (isUndirected ? "*Edges" : "*Arcs") << "\n";
  rows << "#source target " << (printFlow ? "flow" : "weight") << "\n";
  network.forEachLink([&](unsigned int s, unsigned int t, double weight, double flow) {
    rows << network.nodeId(s) << " " << network.nodeId(t) << " " << (printFlow ? flow : weight) << "\n";
  });
  rows.flush();
  outFile.commit();
}

} // namespace infomap
