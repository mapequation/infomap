/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OUTPUT_H_
#define OUTPUT_H_

#include <map>
#include <string>
#include <utility>

namespace infomap {

struct Config;
struct PartitionResult;
struct RunRecord;

// Each writes a file and returns its name. An empty `filename` gives the default one, from the
// output directory and the name of the network. With `states`, the leaf nodes of a higher-order
// network are its state nodes, and otherwise the physical nodes of each module.

std::string writeTree(const PartitionResult& result, const std::string& filename, bool states);

std::string writeFlowTree(const PartitionResult& result, const std::string& filename, bool states);

std::string writeNewickTree(const PartitionResult& result, const std::string& filename, bool states);

std::string writeJsonTree(const PartitionResult& result, const std::string& filename, bool states, bool writeLinks);

std::string writeCsvTree(const PartitionResult& result, const std::string& filename, bool states);

std::string writeClu(const PartitionResult& result, const std::string& filename, bool states, int moduleIndexLevel);

// What a reader needs to reproduce a run, as one JSON object: version, the
// argument string, the effective seed and trial counts, the canonical config
// and its fingerprint, and the identity of the network, cluster-data and
// metadata files (null when unknown). The same values the artifact headers and
// the manifest carry, for programmatic access from the bindings.
std::string provenanceJson(const Config& config, const RunRecord& run);

} // namespace infomap

#endif // OUTPUT_H_
