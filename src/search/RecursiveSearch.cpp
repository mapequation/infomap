/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionQueue.h"
#include "PartitionSearch.h"
#include "SearchLog.h"
#include "SubPartition.h"
#include "../utils/Console.h"
#include "../utils/FaultInjection.h"
#include "../utils/Log.h"
#include "../utils/format.h"

#include <algorithm>
#include <exception>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

// Sub-modules with fewer children than this are partitioned inline by the
// task that found them instead of as their own task, keeping the task count
// proportional to the work that can actually run in parallel.
constexpr unsigned int minChildDegreeForPartitionTask = 16;

namespace detail {
  // Per-module result of the recursive partitioning task graph. Children are
  // sized once before their tasks are spawned, so each task writes only its
  // own record through a stable address.
  struct PartitionTaskRecord {
    double indexCodelength = 0.0;
    double moduleCodelength = 0.0;
    double leafCodelength = 0.0;
    double queueFlow = 0.0; // flow of the sub-queue spawned from this module
    std::vector<PartitionTaskRecord> children;
    // An error from this module's task. It must not escape the OpenMP task, so it is
    // kept here and rethrown once the task graph has joined.
    std::exception_ptr error;
  };

  inline void rethrowFirstError(const std::vector<PartitionTaskRecord>& records)
  {
    for (const auto& record : records) {
      if (record.error)
        std::rethrow_exception(record.error);
      rethrowFirstError(record.children);
    }
  }
} // namespace detail

unsigned int PartitionSearch::recursivePartition()
{
  double indexCodelength = getIndexCodelength();
  double hierarchicalCodelength = m_hierarchicalCodelength;

  std::vector<std::string> prettyCompression;
  auto progress = Console().progress("Recursive");
  progress.update("working…");

  PartitionQueue partitionQueue;
  std::string queueSource;
  if (m_config.fastHierarchicalSolution > 0) {
    queueLeafModules(partitionQueue);
    // The level of the queue is the depth of the deepest queued module
    queueSource = fmt::format(FMT_STRING("{} sub modules on level {}"), partitionQueue.size(), partitionQueue.level);
  } else {
    queueTopModules(partitionQueue);
    queueSource = fmt::format(FMT_STRING("{} top modules"), partitionQueue.size());
    double moduleCodelength = 0.0;
    for (auto& module : m_root)
      moduleCodelength += module.codelength;
    // The tree-level term, as calcCodelengthOnTree adds it: no node holds it, and
    // without it a tree with K != K_pref top modules was reported |K - K_pref| short.
    hierarchicalCodelength = indexCodelength + moduleCodelength + calcTreeCodelengthCost(numTopModules());
  }
  Console::detail(1, "recursive: from {}, codelength {:g} + {:g} = {}", queueSource, indexCodelength, hierarchicalCodelength - indexCodelength, logText(hierarchicalCodelength));

  double sumConsolidatedCodelength = hierarchicalCodelength - partitionQueue.moduleCodelength;

  const bool shouldMuteNestedMainRun = isMainSearch() && !Log::isThreadMuted();
  bool isSilent = false;
  if (shouldMuteNestedMainRun) {
    isSilent = Log::isSilent();
  }

  // Run the whole recursion as a task graph: every module is one task that
  // spawns tasks for its accepted sub-modules, so threads flow from finished
  // branches into deeper levels instead of waiting at per-level barriers.
  // Each sub-search re-seeds from the config seed, so per-module results are
  // independent of execution order. Per-module statistics are recorded and
  // aggregated afterwards level by level, so the sums do not depend on it either.
  const unsigned int startLevel = partitionQueue.level;
  std::vector<detail::PartitionTaskRecord> rootRecords(partitionQueue.size());

  if (shouldMuteNestedMainRun)
    Log::setSilent(true);

  {
    // Spawn the largest modules first so the dominant subtrees start immediately
    std::vector<PartitionQueue::size_t> spawnOrder(partitionQueue.size());
    std::iota(spawnOrder.begin(), spawnOrder.end(), PartitionQueue::size_t { 0 });
    std::sort(spawnOrder.begin(), spawnOrder.end(), [&partitionQueue](PartitionQueue::size_t a, PartitionQueue::size_t b) {
      return partitionQueue[a]->data.flow > partitionQueue[b]->data.flow;
    });

#ifdef _OPENMP
#pragma omp parallel
#pragma omp single
#endif
    {
#ifdef _OPENMP
      recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#endif
      for (auto moduleIndex : spawnOrder) {
        // Stop spawning once cancelled; never throw inside the task region.
        if (isInterruptRequested())
          break;
        InfoNode* module = partitionQueue[moduleIndex];
        detail::PartitionTaskRecord* record = &rootRecords[moduleIndex];
#ifdef _OPENMP
#pragma omp task firstprivate(module, record)
#endif
        partitionModuleRecursively(*module, startLevel, *record);
      }
#ifdef _OPENMP
#pragma omp taskwait
#endif
    }
  }

  if (shouldMuteNestedMainRun)
    Log::setSilent(isSilent);

  // Tasks have joined: throwing here is safe (outside any OpenMP block) and
  // aborts the recursion if a sub-run failed or a cancel was requested while tasks ran.
  detail::rethrowFirstError(rootRecords);
  m_control.throwIfInterrupted();

  // Aggregate the recorded statistics level by level, with the records of a level in the
  // order of their parents.
  std::vector<const detail::PartitionTaskRecord*> levelRecords;
  levelRecords.reserve(rootRecords.size());
  for (auto& record : rootRecords)
    levelRecords.push_back(&record);

  unsigned int level = startLevel;
  double queueFlow = partitionQueue.flow;
  while (!levelRecords.empty()) {
    const auto levelNum = level;
    const auto levelFlowPct = queueFlow * 100;
    const auto levelModules = levelRecords.size();

    double sumIndexCodelength = 0.0;
    double sumModuleCodelengths = 0.0;
    double sumLeafCodelength = 0.0;
    std::vector<const detail::PartitionTaskRecord*> nextLevelRecords;
    double nextQueueFlow = 0.0;
    for (const auto* record : levelRecords) {
      sumIndexCodelength += record->indexCodelength;
      sumModuleCodelengths += record->moduleCodelength;
      sumLeafCodelength += record->leafCodelength;
      if (!record->children.empty()) {
        nextQueueFlow += record->queueFlow;
        for (const auto& child : record->children)
          nextLevelRecords.push_back(&child);
      }
    }

    double leftToImprove = sumModuleCodelengths;
    sumConsolidatedCodelength += sumIndexCodelength + sumLeafCodelength;
    double limitCodelength = sumConsolidatedCodelength + leftToImprove;

    const double recursiveCompression = hierarchicalCodelength < 1e-16 ? 0.0 : (hierarchicalCodelength - limitCodelength) / hierarchicalCodelength * 100;
    prettyCompression.push_back(logPercent(recursiveCompression));
    if (isLogVisible())
      progress.update(fmt::format(FMT_STRING("working… {} levels · codelength {}"), levelNum, logText(limitCodelength)));
    Console::detail(1, "level {}: {} modules ({:g}% flow) {} codelength {:.6g} + {:.6g} (+{:.6g} to improve) = {} bits", levelNum, levelModules, levelFlowPct, Console::arrow(), sumIndexCodelength, sumLeafCodelength, leftToImprove, logText(limitCodelength));

    hierarchicalCodelength = limitCodelength;

    levelRecords = std::move(nextLevelRecords);
    queueFlow = nextQueueFlow;
    ++level;
  }

  // Store resulting hierarchical codelength
  m_hierarchicalCodelength = hierarchicalCodelength;
  checkInvariants(m_root, "the recursive search");

  if (isLogVisible())
    progress.finish(fmt::format(FMT_STRING("{} {} {} levels, codelength {}"), compressionSummary(prettyCompression), Console::arrow(), level, logText(hierarchicalCodelength)));

  return level;
}

void PartitionSearch::queueTopModules(PartitionQueue& partitionQueue)
{
  // Add modules to partition queue
  unsigned int numNonTrivialModules = 0;
  partitionQueue.resize(numTopModules());
  double sumFlow = 0.0;
  double sumNonTrivialFlow = 0.0;
  double sumModuleCodelength = 0.0;
  unsigned int moduleIndex = 0;
  for (auto& module : m_root) {
    partitionQueue[moduleIndex] = &module;
    sumFlow += module.data.flow;
    sumModuleCodelength += module.codelength;
    if (module.childDegree() > 1) {
      ++numNonTrivialModules;
      sumNonTrivialFlow += module.data.flow;
    }
    ++moduleIndex;
  }
  partitionQueue.flow = sumFlow;
  partitionQueue.numNonTrivialModules = numNonTrivialModules;
  partitionQueue.nonTrivialFlow = sumNonTrivialFlow;
  partitionQueue.indexCodelength = getIndexCodelength();
  partitionQueue.moduleCodelength = sumModuleCodelength;
  partitionQueue.level = 1;
}

void PartitionSearch::queueLeafModules(PartitionQueue& partitionQueue)
{
  unsigned int numLeafModules = 0;
  for (auto& node : m_root.infomapTree()) {
    if (node.isLeafModule())
      ++numLeafModules;
  }

  // Add modules to partition queue
  partitionQueue.resize(numLeafModules);
  unsigned int numNonTrivialModules = 0;
  double sumFlow = 0.0;
  double sumNonTrivialFlow = 0.0;
  double sumModuleCodelength = 0.0;
  unsigned int moduleIndex = 0;
  unsigned int maxDepth = 0;
  for (auto it = m_root.begin_tree(); !it.isEnd(); ++it) {
    if (it->isLeafModule()) {
      auto& module = *it;
      partitionQueue[moduleIndex] = it.current();
      sumFlow += module.data.flow;
      sumModuleCodelength += module.codelength;
      if (module.childDegree() > 1) {
        ++numNonTrivialModules;
        sumNonTrivialFlow += module.data.flow;
      }
      maxDepth = std::max(maxDepth, it.depth());
      ++moduleIndex;
    }
  }
  partitionQueue.flow = sumFlow;
  partitionQueue.numNonTrivialModules = numNonTrivialModules;
  partitionQueue.nonTrivialFlow = sumNonTrivialFlow;
  partitionQueue.indexCodelength = getIndexCodelength();
  partitionQueue.moduleCodelength = sumModuleCodelength;
  partitionQueue.level = maxDepth;
}

void PartitionSearch::partitionModuleRecursively(InfoNode& module, unsigned int level, detail::PartitionTaskRecord& record) const noexcept
{
  // Runs as an OpenMP task, which no exception may leave: keep it on the record,
  // recursivePartition rethrows it once the task graph has joined.
  try {
    partitionModule(module, level, record);
  } catch (...) {
    record.error = std::current_exception();
  }
}

void PartitionSearch::partitionModule(InfoNode& module, unsigned int level, detail::PartitionTaskRecord& record) const
{
  module.codelength = calcCodelength(module);

  // Inside an OpenMP task: bail without throwing; recursivePartition throws once
  // after the region.
  if (isInterruptRequested()) {
    record.leafCodelength = module.codelength;
    return;
  }

  // If only trivial substructure is to be found, no need to create infomap instance to find sub-module structures.
  if (module.childDegree() <= 2) {
    record.leafCodelength = module.codelength;
    return;
  }

  // The last coarse-tuning searched these nodes on their own too, and kept them together
  const unsigned int firstSubModule = module.firstChild->subModule;
  if (firstSubModule != InfoNode::noSubModule
      && std::all_of(module.begin_child(), module.end_child(), [firstSubModule](const InfoNode& child) { return child.subModule == firstSubModule; })) {
    record.leafCodelength = module.codelength;
    return;
  }

  double oldModuleCodelength = module.codelength;

  faultinjection::inject(faultinjection::Site::RecursiveSubNetwork);
  auto subSearch = makeSubSearch();
  subSearch->initNetwork(module);
  // Two-level partition and super modules, without the recursion
  subSearch->getConfig().onlySuperModules = true;
  // No exception may leave the OpenMP task. An interrupt leaves the module as it was, and
  // recursivePartition throws it again after the parallel region.
  try {
    subSearch->run();
  } catch (const InterruptionError&) {
    record.leafCodelength = module.codelength;
    return;
  } catch (const std::exception&) {
    record.leafCodelength = module.codelength;
    record.error = std::current_exception();
    return;
  }

  double subCodelength = subSearch->getHierarchicalCodelength();
  double subIndexCodelength = subSearch->root().codelength;
  double subModuleCodelength = subCodelength - subIndexCodelength;
  unsigned int numSubModules = subSearch->numTopModules();
  bool trivialSubPartition = numSubModules == 1 || numSubModules == module.childDegree();
  // Bias the refinement accept test by the local recursion depth (level + 1).
  const double subPrefBias = m_config.twoLevel
      ? 0.0
      : prefLevelsBias(m_config.preferredNumberOfLevels, m_config.preferredNumberOfLevelsStrength, level + 1);
  bool improvedCodelength = subCodelength < oldModuleCodelength - m_config.minimumCodelengthImprovement + subPrefBias;

  if (trivialSubPartition || !improvedCodelength) {
    Console::detail(1, "leaving the module whole");
    record.leafCodelength = module.codelength;
    return;
  }

  // Improvement
  PartitionQueue subQueue;
  subSearch->queueTopModules(subQueue);
  record.moduleCodelength = subModuleCodelength;
  record.queueFlow = subQueue.flow;

  const auto numSubModulesQueued = subQueue.size();
  // Sized once before spawning so child records have stable addresses
  record.children.resize(numSubModulesQueued);

  // Materialize this sub-partition into real children of `module`, then dispose
  // the sub-search so its working set (cloned active network + pools + maps) is
  // freed immediately instead of being held live until the whole recursion ends.
  // Top-down: `module`'s children are original main-tree leaves, so the new
  // sub-module nodes reparent originals (never clones-of-clones).
  // New module nodes are heap-allocated (NOT the instance pool): the
  // task graph runs this function concurrently and ObjectPool is per-instance,
  // not thread-safe; malloc is. They are few, and InfoNode teardown deletes
  // non-pool nodes via `delete`. Until they are attached they are owned here, and
  // everything that can throw runs before `module` lets go of its leaves, so a
  // failure leaves the tree as it was and frees what was built.
  std::vector<InfoNode*> materializedSubModules(numSubModulesQueued, nullptr);
  {
    std::vector<std::unique_ptr<InfoNode>> ownedSubModules;
    ownedSubModules.reserve(numSubModulesQueued);
    for (unsigned int k = 0; k < numSubModulesQueued; ++k) {
      InfoNode* cloneSubModule = subQueue[k];
      cloneSubModule->index = k; // To find the new node from the old, which is about to go
      ownedSubModules.push_back(std::make_unique<InfoNode>(cloneSubModule->data));
      InfoNode* newSubModule = ownedSubModules.back().get();
      newSubModule->codelength = cloneSubModule->codelength;
      copyModuleAggregates(*newSubModule, *cloneSubModule);
      materializedSubModules[k] = newSubModule;
    }

    std::vector<InfoNode*> originalLeaves;
    originalLeaves.reserve(module.childDegree());
    for (auto& child : module)
      originalLeaves.push_back(&child);

    // The sub-search clones `module`'s leaves 1:1 in the same order, so clone
    // leaf i corresponds to original leaf i. Assert that invariant explicitly:
    // an indexed loop with a size check fails fast with a clear error if future
    // subnetwork-generation changes ever break it, instead of walking the clone
    // iterator past end() (UB / SIGSEGV).
    const auto& cloneLeaves = subSearch->leafNodes();
    if (cloneLeaves.size() != originalLeaves.size())
      throw std::logic_error("PartitionSearch::partitionModuleRecursively(): sub-search leaf count does not match the module's original leaves");
    std::vector<InfoNode*> leafParents(originalLeaves.size());
    for (std::size_t i = 0; i < originalLeaves.size(); ++i) {
      const InfoNode* cloneSubModule = cloneLeaves[i]->parent;
      if (cloneSubModule->index >= numSubModulesQueued || subQueue[cloneSubModule->index] != cloneSubModule)
        throw std::logic_error("PartitionSearch::partitionModuleRecursively(): a leaf of the sub-search is not in one of its top modules");
      leafParents[i] = materializedSubModules[cloneSubModule->index];
    }

    faultinjection::inject(faultinjection::Site::RecursiveMaterialize);

    // Nothing below throws until the sub-search is gone.
    module.releaseChildren();
    for (std::size_t i = 0; i < originalLeaves.size(); ++i) {
      leafParents[i]->addChild(originalLeaves[i]);
      if (cloneLeaves[i]->subModule != InfoNode::noSubModule)
        originalLeaves[i]->subModule = cloneLeaves[i]->subModule;
    }
    for (auto& newSubModule : ownedSubModules)
      module.addChild(newSubModule.release());

    // module takes the place of the root of the sub-search, but is priced where it sits:
    // the root of the sub-search has no exit codeword, module does, and the entropy
    // correction charges a free parameter for it.
    subSearch.reset();
    module.codelength = calcCodelength(module);
  }
#if INFOMAP_CHECK_INVARIANTS
  // The sub-partition was kept on subCodelength, so the subtree now in its place must price
  // to it. Only the sub-module terms compare like with like. The index term moved from
  // the sub-search root to module, which prices the same codewords except under the entropy
  // correction: the root has no exit codeword and module does. The rest of the
  // sub-search's codelength is compared whole, so a tree-level term the parent tree does not
  // charge, such as a module-count preference leaking into the sub-search, fails here.
  // oldModuleCodelength is calcCodelength(module) by construction above.
  {
    double pricedSubModuleCodelength = 0.0;
    for (const InfoNode* subModule : materializedSubModules)
      pricedSubModuleCodelength += calcCodelength(*subModule);
    checkCodelength(subModuleCodelength, pricedSubModuleCodelength, "keeping a sub-partition");
  }
#endif
  record.indexCodelength = module.codelength;

  spawnPartitionTasks(materializedSubModules, level + 1, record);
}

// Does nothing but spawn, as test/tsan.supp hides what ThreadSanitizer reports in here
void PartitionSearch::spawnPartitionTasks(const std::vector<InfoNode*>& subModules, unsigned int level, detail::PartitionTaskRecord& record) const
{
  // Spawn the largest sub-modules first so the dominant subtrees start immediately.
  // Children recurse into the materialized real nodes (disjoint subtrees, no shared
  // sub-search), so the task graph is unchanged and no taskwait is needed.
  std::vector<std::size_t> spawnOrder(subModules.size());
  std::iota(spawnOrder.begin(), spawnOrder.end(), std::size_t { 0 });
  std::sort(spawnOrder.begin(), spawnOrder.end(), [&subModules](std::size_t a, std::size_t b) {
    return subModules[a]->data.flow > subModules[b]->data.flow;
  });

  for (auto subModuleIndex : spawnOrder) {
    // Stop spawning once cancelled (in-flight children bail at their own check).
    if (isInterruptRequested())
      break;
    InfoNode* subModule = subModules[subModuleIndex];
    detail::PartitionTaskRecord* childRecord = &record.children[subModuleIndex];
    // Small subtrees run inline: spawning them as tasks costs more in task
    // scheduling and idle-thread stealing than their work is worth.
    // NOLINTNEXTLINE(bugprone-branch-clone) -- the branches differ by the task pragma
    if (subModule->childDegree() < minChildDegreeForPartitionTask) {
      partitionModuleRecursively(*subModule, level, *childRecord);
    } else {
#ifdef _OPENMP
#pragma omp task firstprivate(subModule, childRecord)
#endif
      partitionModuleRecursively(*subModule, level, *childRecord);
    }
  }
  // No taskwait needed: child tasks only write their own records, which outlive
  // them, and all tasks complete before the spawning parallel region ends.
}

} // namespace infomap
