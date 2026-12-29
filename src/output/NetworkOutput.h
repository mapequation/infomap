/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef NETWORK_OUTPUT_H_
#define NETWORK_OUTPUT_H_

#include <string>

namespace infomap {

struct Config;
class Network;

// The settings are those of the run. The network has its own.

// Write the state nodes with their physical nodes, and the links between them
void writeStateNetwork(const Network& network, const Config& config, const std::string& filename);

// Write the network as a first-order Pajek network, where state nodes are treated as
// physical nodes
void writePajekNetwork(const Network& network, const Config& config, const std::string& filename, bool printFlow = false);

} // namespace infomap

#endif // NETWORK_OUTPUT_H_
