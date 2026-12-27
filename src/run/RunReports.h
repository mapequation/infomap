/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUN_REPORTS_H_
#define RUN_REPORTS_H_

#include "../io/RunReport.h"

namespace infomap {

class TimingRegistry;
struct PartitionResult;
struct RunResult;
struct ThreadBudget;

/**
 * Write the JSON reports that the settings ask for: the summary, the timing, the run manifest
 * and the results of the trials, for merging with the trials of other runs.
 *
 * @param partitionResult the best solution
 * @param network the size of the network, which may be released when the reports are written
 */
void writeRunReports(const RunResult& result, const PartitionResult& partitionResult, const RunReportNetwork& network, const ThreadBudget& threadBudget, TimingRegistry& timing);

} // namespace infomap

#endif // RUN_REPORTS_H_
