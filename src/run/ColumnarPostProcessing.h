/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNAR_POST_PROCESSING_H_
#define COLUMNAR_POST_PROCESSING_H_

#include "PostProcessingLog.h"

namespace infomap {

struct Config;
struct RunResult;
class ColumnarSearch;
class PartitionSearch;
class RunnerUpTrees;
class TimingRegistry;

/**
 * What a columnar run does once, when its trials are done: the steps that take too long for every
 * trial, or that give a tree which the search itself cannot have. Each of them is kept only if the
 * codelength gets shorter.
 */
class ColumnarPostProcessing {
public:
  ColumnarPostProcessing(PartitionSearch& search, ColumnarSearch& columnar, RunnerUpTrees& trees, RunResult& result, TimingRegistry& timing);

  // Returns whether the best tree is another one than before. If so the search has it, and the
  // result is that of the new tree.
  bool run(double oneLevelCodelength, unsigned long firstTrialSeed);

private:
  bool searchTwoLevelIfOneModule(double oneLevelCodelength, unsigned long firstTrialSeed);
  bool repair();
  bool repairTrees();
  bool dissolveBest(bool isInMemory);
  bool dissolveRunnerUp();
  void takeTree(bool isInMemory);

  PartitionSearch& m_search;
  const Config& m_config;
  ColumnarSearch& m_columnar;
  RunnerUpTrees& m_trees;
  RunResult& m_result;
  TimingRegistry& m_timing;
  PostProcessingLog m_log;
};

} // namespace infomap

#endif // COLUMNAR_POST_PROCESSING_H_
