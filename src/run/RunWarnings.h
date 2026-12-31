/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUN_WARNINGS_H_
#define RUN_WARNINGS_H_

namespace infomap {

struct Config;
class Network;
struct DuplicateClusterIds;

// Warnings about what a run was asked for and does not do. They belong to the run and not to
// the search: they are given once, by the main instance, also when a worker runs each trial.

/**
 * Warn about node ids that the initial partition gives more than once.
 */
void warnAboutDuplicateIds(const DuplicateClusterIds& duplicates, const Config& config);

/**
 * Warn about options that are accepted, shown among the options of the run and recorded in
 * its metadata, but do not act on this input or together with the other options.
 *
 * Call it when the network is classified and the flow is calculated, as both settle options.
 */
void warnAboutOptionsNotApplied(const Config& config, const Network& network, bool haveInitialPartition, bool objectiveHasParameters);

/**
 * Warn if the run is given --weight-threshold or --no-self-links, and the network already has
 * links that they would have left out as they were added.
 */
void warnAboutLinksNotLeftOut(const Config& config, const Network& network);

/**
 * Warn if --multilayer-layerwise-start is given and the run cannot start within the layers.
 */
void warnAboutLayerwiseStartNotApplied(const Config& config, bool haveFactoredLinks, bool haveInitialPartition);

} // namespace infomap

#endif // RUN_WARNINGS_H_
