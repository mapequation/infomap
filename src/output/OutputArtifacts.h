/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OUTPUT_ARTIFACTS_H_
#define OUTPUT_ARTIFACTS_H_

#include "OutputPlan.h"

namespace infomap {

class Network;
struct NetworkFlow;
struct PartitionResult;

// Write the files about the network that the settings ask for, before or after the flow is
// calculated
void writeNetworkArtifacts(const Network& network, const NetworkFlow& flow, const Config& config, OutputPhase phase);

// Write the files with the partition that the settings ask for: of the best trial, or with
// --print-all-trials those of its own for a trial, by its number from 1
void writeResultArtifacts(const PartitionResult& result, unsigned int trial = 0);

} // namespace infomap

#endif // OUTPUT_ARTIFACTS_H_
