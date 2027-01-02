/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_CHECKS_H_
#define FLOW_CHECKS_H_

#include <vector>

namespace infomap {

struct Config;
class InfoNode;
class LeafIds;
class Network;
struct NetworkFlow;

// Checks on the flow a run is about to code, and on the flow of the modules it found. Only a
// run makes them: initNetwork() is public C++ API that callers legitimately use before any
// flow has been calculated.

/**
 * Whether the flow on the nodes sums to 1. A network without links has no flow, and neither
 * an unconverged power iteration nor --skip-adjust-bipartite-flow gives a normalized one.
 */
bool isFlowNormalized(const Config& config, const Network& network, const NetworkFlow& flow);

/**
 * Check that the flow defines a codelength, and warn if it does not sum to 1.
 * @throws InfomapError if the flow is degenerate or negative
 */
void checkFlow(double sumNodeFlow, const std::vector<InfoNode*>& leafNodes, const LeafIds& ids, const Config& config, const Network& network, const NetworkFlow& flow);

/**
 * Check that no module has negative flow.
 * @param rateScale the scale of enter and exit flow, see PartitionTree::rateScale()
 * @throws InfomapError if one has
 */
void checkNoNegativeModuleFlow(InfoNode& root, double rateScale);

} // namespace infomap

#endif // FLOW_CHECKS_H_
