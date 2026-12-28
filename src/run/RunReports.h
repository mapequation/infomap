/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUN_REPORTS_H_
#define RUN_REPORTS_H_

namespace infomap {

class TimingRegistry;
struct PartitionResult;
struct RunResult;

/**
 * Write the JSON reports that the settings ask for: the summary, the timing, the run manifest
 * and the results of the trials, for merging with the trials of other runs.
 *
 * @param best the partition of the best trial
 */
void writeRunReports(const RunResult& result, const PartitionResult& best, TimingRegistry& timing);

} // namespace infomap

#endif // RUN_REPORTS_H_
