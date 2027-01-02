/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SEARCH_ENGINE_H_
#define SEARCH_ENGINE_H_

#include "../network/InitialPartition.h"
#include "../output/PerLevelCodelength.h"

#include <functional>
#include <memory>
#include <vector>

namespace infomap {

struct ColumnarLevel;
struct RunResult;
class Network;
struct NetworkFlow;
class PartitionSearch;
class TimingRegistry;

// A trial that is done. Its tree is still in the search that ran it.
struct FinishedTrial {
  unsigned int index = 0;
  double codelength = 0.0;
  std::vector<PerLevelStat> levels;
};

/**
 * Runs trials on one PartitionSearch, which has the leaf nodes and gets the tree that is found. One
 * thread uses it at a time.
 */
class TrialSearch {
public:
  TrialSearch() = default;
  virtual ~TrialSearch() = default;
  TrialSearch(const TrialSearch&) = delete;
  TrialSearch& operator=(const TrialSearch&) = delete;

  // Search for the best tree, from the leaf nodes or from the partition the tree has. The index is
  // that of the trial.
  virtual void run(unsigned int trialIndex) = 0;

  // Take the codelength from the tree as it is, without a search
  virtual void scoreTree() = 0;

  // The PartitionSearch has got the tree of a trial back, made from the paths to its leaf nodes
  virtual void scoreRestoredTree(double /*codelength*/) {}

  // An engine can remember more trees than the best one, to go on with in SearchEngine::improveBest().
  // First tell about the trial that is done, and then ask if its tree can be needed.
  virtual void describeTrial(const FinishedTrial& /*trial*/) {}
  virtual bool mayRememberTree() const { return false; }

  // Remember what is needed of the trial. `result` is that of the trials before this one, and `tree`
  // makes the list of the tree. Not from several threads at a time.
  virtual void rememberTrial(bool /*isBest*/, RunResult& /*result*/, const std::function<NodePaths()>& /*tree*/) {}
};

/**
 * The search engine of a run: it makes the searches for the trials, and has what they share. The
 * rest of the run does not know which engine it is.
 */
class SearchEngine {
public:
  SearchEngine() = default;
  virtual ~SearchEngine() = default;
  SearchEngine(const SearchEngine&) = delete;
  SearchEngine& operator=(const SearchEngine&) = delete;

  // The links of the network for PartitionSearch::initNetwork() to read, or null if the tree is to
  // store them itself
  virtual std::shared_ptr<const ColumnarLevel> leafLevel() const { return nullptr; }

  // Each thread of parallel trials makes one of its own, and the run has one for its PartitionSearch
  virtual std::unique_ptr<TrialSearch> makeTrialSearch(PartitionSearch& search) = 0;
  virtual TrialSearch& mainSearch() = 0;

  // Whether --inner-parallelization is another search, and not only the use of more threads
  virtual bool innerParallelizationChangesSearch() const { return false; }

  // Improve the best tree when the trials are done. Returns whether it is another one than before.
  // If so the PartitionSearch of the run has it, and the result is that of the new tree.
  virtual bool improveBest(RunResult& /*result*/, unsigned long /*firstTrialSeed*/) { return false; }
};

/**
 * Make the engine that the settings of the search ask for. The network and its flow are not
 * needed after this.
 * @param haveInitialPartition whether the trials start from a given partition
 */
std::unique_ptr<SearchEngine> makeSearchEngine(PartitionSearch& search, const Network& network, const NetworkFlow& flow, bool haveInitialPartition, TimingRegistry& timing);

} // namespace infomap

#endif // SEARCH_ENGINE_H_
