/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUN_SUMMARY_H_
#define RUN_SUMMARY_H_

namespace infomap {

class Date;
class InfomapBase;
class Network;
class Stopwatch;
struct Config;
struct RunResult;

// What a run tells about itself in the log, before and after the trials.

void printRunStart(const Config& config, const Date& startDate, unsigned int numInitialModuleIds);

void printRunEnd(const Date& endDate, const Stopwatch& elapsedTime);

/**
 * Print the trials and the best solution, which the instance holds.
 */
void printRunSummary(const RunResult& result, const InfomapBase& infomap, const Network& network);

} // namespace infomap

#endif // RUN_SUMMARY_H_
