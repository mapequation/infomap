/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RecursiveSearch.h"
#include "../PartitionSearch.h"
#include "../PreferredLevels.h"
#include "../SearchInvariants.h"
#include "../SearchLog.h"
#include "../../utils/Console.h"
#include "../../utils/FaultInjection.h"
#include "../../utils/Log.h"
#include "../../utils/ThreadConfig.h"

#include <algorithm>
#include <exception>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

namespace {
  /**
   * What the search within one module found. The records form a tree of their own, beside the one
   * of the nodes. They are summed when all tasks have ended, so that the sums do not depend on the
   * order that the tasks ran in.
   */
  struct ModuleRecord {
    double indexCodelength = 0.0; // Of the module, if it got sub-modules
    double moduleCodelength = 0.0; // Of those as they were found, before the search within them
    double leafCodelength = 0.0; // Of the module, if it did not
    double subModuleFlow = 0.0;
    // One for each sub-module. Sized before their tasks start, so that each task has a place of its
    // own to write to.
    std::vector<ModuleRecord> subModules;
    // No exception may leave a task, so it is kept here and thrown when all have ended
    std::exception_ptr error;
  };

  // Sub-modules with fewer children than this are searched by the task that found them, as they
  // take less time than it takes to start a task
  constexpr unsigned int minChildDegreeForTask = 16;

  void rethrowFirstError(const std::vector<ModuleRecord>& records)
  {
    for (const auto& record : records) {
      if (record.error)
        std::rethrow_exception(record.error);
      rethrowFirstError(record.subModules);
    }
  }

  // Modules on one level, or the leaf modules at the end of each branch
  struct ModulesToSearch {
    std::vector<ModuleNode*> modules;
    unsigned int level = 1; // Of the deepest
    double flow = 0.0;
    double codelength = 0.0;
  };

  ModulesToSearch topModules(ModuleNode& root)
  {
    ModulesToSearch top;
    top.modules.reserve(root.childDegree());
    for (ModuleNode& module : root.childModules()) {
      top.modules.push_back(&module);
      top.flow += module.data.flow;
      top.codelength += module.codelength;
    }
    return top;
  }

  ModulesToSearch leafModules(ModuleNode& root)
  {
    ModulesToSearch bottom;
    bottom.level = 0;
    const auto modules = root.modules();
    for (auto it = modules.begin(); it != modules.end(); ++it) {
      if (!it->isLeafModule())
        continue;
      bottom.modules.push_back(&*it);
      bottom.flow += it->data.flow;
      bottom.codelength += it->codelength;
      bottom.level = std::max(bottom.level, it.depth());
    }
    return bottom;
  }

  // The places of the modules with the largest first. The threads then do not wait for one of
  // them at the end.
  std::vector<std::size_t> orderLargestFirst(const std::vector<ModuleNode*>& modules)
  {
    std::vector<std::size_t> order(modules.size());
    std::iota(order.begin(), order.end(), std::size_t { 0 });
    std::sort(order.begin(), order.end(), [&modules](std::size_t a, std::size_t b) {
      return modules[a]->data.flow > modules[b]->data.flow;
    });
    return order;
  }

  bool canHaveSubModules(const ModuleNode& module, const ModuleTree& tree)
  {
    if (module.childDegree() <= 2)
      return false;
    // The last coarse-tuning searched the module too. If it kept the nodes together, so would this.
    const unsigned int subModule = tree.subModule(*module.firstChild());
    return subModule == ModuleTree::noSubModule
        || std::any_of(module.begin(), module.end(), [&](const InfoNode& child) { return tree.subModule(child) != subModule; });
  }

  /**
   * Searches within modules, and within the modules that it finds there.
   *
   * The searches run as tasks side by side. Each task changes only its own module and record, and
   * reads the rest of the tree, so the search that has the tree is const here.
   */
  class RecursiveSearch {
  public:
    explicit RecursiveSearch(PartitionSearch& search) : m_search(search), m_tree(search.tree()), m_moduleTree(search.tree().moduleTree()), m_config(search.getConfig()) {}

    void search(const ModulesToSearch& start, std::vector<ModuleRecord>& records) const;

  private:
    // Search within each module in the order given, each with its own record. Those with fewer
    // children than minChildDegree get no task of their own.
    void spawnPartitionTasks(const std::vector<ModuleNode*>& modules, const std::vector<std::size_t>& order, unsigned int level, std::vector<ModuleRecord>& records, unsigned int minChildDegree) const noexcept;

    // The body of a task: partitionModule(), with any exception kept on the record
    void partitionModuleRecursively(ModuleNode& module, unsigned int level, ModuleRecord& record) const noexcept;

    // Search for modules within a module, and then within those
    void partitionModule(ModuleNode& module, unsigned int level, ModuleRecord& record) const;

    bool isBetterWithSubModules(const ModuleNode& module, const PartitionTree& subTree, unsigned int subModuleLevel) const;

    // Put the nodes of a module in new modules within it, as a search on them found. Returns those.
    std::vector<ModuleNode*> moveIntoSubModules(ModuleNode& module, std::unique_ptr<PartitionSearch> subSearch) const;

    const PartitionSearch& m_search;
    const PartitionTree& m_tree;
    ModuleTree& m_moduleTree; // Where the tasks note the sub-module of each leaf node
    const Config& m_config;
  };

  // Every module is a task, which starts a task for each of the sub-modules it finds. The threads
  // then go on from the branches that are done to those that are not, and never wait for a level.
  // A search within a module takes its random numbers from the seed of the run, so what it finds
  // does not depend on the order.
  void RecursiveSearch::search(const ModulesToSearch& start, std::vector<ModuleRecord>& records) const
  {
    const bool shouldSilence = m_search.isMainSearch() && !Log::isThreadMuted();
    Log::ScopedSilentRestore restoreSilent(shouldSilence);
    if (shouldSilence)
      Log::setSilent(true);

    // Sorted here, since it takes memory and no exception may leave a parallel region
    const auto order = orderLargestFirst(start.modules);
#ifdef _OPENMP
    if (omp_in_parallel()) {
      // A trial beside others. Its tasks go to the threads that have no trial left.
#pragma omp taskgroup
      spawnPartitionTasks(start.modules, order, start.level, records, 0);
    } else {
      const bool startsWithThisThread = mayMakeTasks();
#pragma omp parallel if (m_search.isWorthThreads())
      if (omp_get_thread_num() == (startsWithThisThread ? 0 : omp_get_num_threads() - 1)) {
        m_search.recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
        spawnPartitionTasks(start.modules, order, start.level, records, 0);
      }
    }
#else
    spawnPartitionTasks(start.modules, order, start.level, records, 0);
#endif

    restoreSilent.restore();
    rethrowFirstError(records);
    m_search.throwIfInterrupted();
  }

  // Does nothing but spawn, as test/tsan.supp hides what ThreadSanitizer reports in here
  void RecursiveSearch::spawnPartitionTasks(const std::vector<ModuleNode*>& modules, const std::vector<std::size_t>& order, unsigned int level, std::vector<ModuleRecord>& records, unsigned int minChildDegree) const noexcept
  {
    const bool isShared = mayMakeTasks();
    for (const auto i : order) {
      // No exception may leave the task region, so search() throws after it
      if (m_search.isInterruptRequested())
        break;
      ModuleNode* module = modules[i];
      ModuleRecord* record = &records[i];
      // NOLINTNEXTLINE(bugprone-branch-clone) -- the branches differ by the task pragma
      if (!isShared || module->childDegree() < minChildDegree) {
        partitionModuleRecursively(*module, level, *record);
      } else {
#ifdef _OPENMP
#pragma omp task firstprivate(module, record)
#endif
        partitionModuleRecursively(*module, level, *record);
      }
    }
    // Nothing to wait for: the tasks write only to their own modules and records, which outlive
    // them, and they all end before search() goes on
  }

  void RecursiveSearch::partitionModuleRecursively(ModuleNode& module, unsigned int level, ModuleRecord& record) const noexcept
  {
    try {
      partitionModule(module, level, record);
    } catch (const InterruptionError&) { // NOLINT(bugprone-empty-catch) -- search() throws it
    } catch (...) {
      record.error = std::current_exception();
    }
  }

  void RecursiveSearch::partitionModule(ModuleNode& module, unsigned int level, ModuleRecord& record) const
  {
    module.codelength = m_tree.calcCodelength(module);
    record.leafCodelength = module.codelength;
    if (m_search.isInterruptRequested() || !canHaveSubModules(module, m_moduleTree))
      return;

    faultinjection::inject(faultinjection::Site::RecursiveSubNetwork);
    auto subSearch = m_search.makeSubSearch();
    subSearch->initNetwork(module);
    // Two-level partition and super modules, without the recursion
    subSearch->getConfig().onlySuperModules = true;
    subSearch->run();

    if (!isBetterWithSubModules(module, subSearch->tree(), level + 1)) {
      Console::detail(1, "leaving the module whole");
      return;
    }

    record.leafCodelength = 0.0;
    record.moduleCodelength = subSearch->tree().getHierarchicalCodelength() - subSearch->tree().root().codelength;
    record.subModuleFlow = topModules(subSearch->tree().root()).flow;
    record.subModules.resize(subSearch->tree().numTopModules());
    // The search is freed here, and not when the recursion within its modules ends
    const auto subModules = moveIntoSubModules(module, std::move(subSearch));
    module.codelength = m_tree.calcCodelength(module);
    record.indexCodelength = module.codelength;

#if INFOMAP_CHECK_INVARIANTS
    // The sub-modules were kept for the codelength that the search gave them, so they must price
    // to it here. The index codebook does not have to: the root of the search has no exit codeword
    // and the module does, which the entropy correction charges for. All the rest is compared, so
    // that a term which only one of the trees has fails here.
    double codelengthHere = 0.0;
    for (const ModuleNode* subModule : subModules)
      codelengthHere += m_tree.calcCodelength(*subModule);
    checkCodelength(m_tree, record.moduleCodelength, codelengthHere, "keeping a sub-partition");
#endif

    spawnPartitionTasks(subModules, orderLargestFirst(subModules), level + 1, record.subModules, minChildDegreeForTask);
  }

  bool RecursiveSearch::isBetterWithSubModules(const ModuleNode& module, const PartitionTree& subTree, unsigned int subModuleLevel) const
  {
    const unsigned int numSubModules = subTree.numTopModules();
    if (numSubModules == 1 || numSubModules == module.childDegree())
      return false;
    const double bias = m_config.twoLevel
        ? 0.0
        : prefLevelsBias(m_config.preferredNumberOfLevels, m_config.preferredNumberOfLevelsStrength, subModuleLevel);
    return subTree.getHierarchicalCodelength() < module.codelength - m_config.minimumCodelengthImprovement + bias;
  }

  // Everything that can throw runs before the module lets go of its nodes, so that a failure leaves
  // the tree as it was and frees what was made.
  std::vector<ModuleNode*> RecursiveSearch::moveIntoSubModules(ModuleNode& module, std::unique_ptr<PartitionSearch> subSearch) const
  {
    // Not from the pool of this search, which the tasks cannot share. They are few.
    std::vector<ModulePtr> newModules;
    newModules.reserve(subSearch->tree().numTopModules());
    std::vector<ModuleNode*> subModules;
    subModules.reserve(subSearch->tree().numTopModules());
    for (ModuleNode& found : subSearch->tree().root().childModules()) {
      found.index = static_cast<unsigned int>(newModules.size());
      newModules.emplace_back(new ModuleNode(found.flowData()));
      subModules.push_back(newModules.back().get());
      subModules.back()->codelength = found.codelength;
      subModules.back()->copyObjectiveData(found);
    }

    // The leaf nodes of the search are copies of the nodes of the module, in the same order
    const auto& copies = subSearch->tree().leafNodes();
    if (copies.size() != module.childDegree())
      throw std::logic_error("RecursiveSearch::moveIntoSubModules(): the search has another number of leaf nodes than the module has nodes");
    for (const InfoNode* copy : copies) {
      if (copy->parent()->parent() != &subSearch->tree().root())
        throw std::logic_error("RecursiveSearch::moveIntoSubModules(): a leaf node of the search is not in one of its top modules");
    }
    faultinjection::inject(faultinjection::Site::RecursiveMaterialize);

    auto nodes = module.takeChildren();
    for (std::size_t i = 0; i < nodes.size(); ++i) {
      InfoNode& node = subModules[copies[i]->parent()->index]->addChild(std::move(nodes[i]));
      const unsigned int subModule = subSearch->tree().moduleTree().subModule(*copies[i]);
      if (subModule != ModuleTree::noSubModule)
        m_moduleTree.setSubModule(node, subModule);
    }
    for (auto& newModule : newModules)
      module.addChild(std::move(newModule));
    return subModules;
  }

  // Add up the codelength of the tree from the records, level by level. Returns the number of levels.
  unsigned int addUpLevels(PartitionTree& tree, const ModulesToSearch& start, const std::vector<ModuleRecord>& records, SearchProgress& progress)
  {
    std::vector<const ModuleRecord*> onLevel;
    onLevel.reserve(records.size());
    for (const auto& record : records)
      onLevel.push_back(&record);

    unsigned int level = start.level;
    double flow = start.flow;
    // Of what no deeper level changes
    double settledCodelength = tree.getHierarchicalCodelength() - start.codelength;
    for (; !onLevel.empty(); ++level) {
      ModuleRecord sum;
      std::vector<const ModuleRecord*> onNextLevel;
      for (const auto* record : onLevel) {
        sum.indexCodelength += record->indexCodelength;
        sum.moduleCodelength += record->moduleCodelength;
        sum.leafCodelength += record->leafCodelength;
        sum.subModuleFlow += record->subModuleFlow;
        for (const auto& subModule : record->subModules)
          onNextLevel.push_back(&subModule);
      }

      settledCodelength += sum.indexCodelength + sum.leafCodelength;
      const double codelength = settledCodelength + sum.moduleCodelength;
      progress.addStep(tree.getHierarchicalCodelength(), codelength);
      progress.update(FMT_STRING("{} levels · codelength {}"), level, logText(codelength));
      Console::detail(1, "level {}: {} modules ({:g}% flow) {} codelength {:.6g} + {:.6g} (+{:.6g} to improve) = {} bits", level, onLevel.size(), flow * 100, Console::arrow(), sum.indexCodelength, sum.leafCodelength, sum.moduleCodelength, logText(codelength));

      tree.setHierarchicalCodelength(codelength);
      flow = sum.subModuleFlow;
      onLevel = std::move(onNextLevel);
    }
    return level;
  }
} // namespace

void recursivePartition(PartitionSearch& search)
{
  const Config& config = search.getConfig();
  PartitionTree& tree = search.tree();
  SearchProgress progress("Recursive");

  const bool startFromLeafModules = config.fastHierarchicalSolution > 0;
  const ModulesToSearch start = startFromLeafModules ? leafModules(tree.root()) : topModules(tree.root());
  const double indexCodelength = search.getIndexCodelength();
  const double codelength = startFromLeafModules ? tree.getHierarchicalCodelength() : indexCodelength + start.codelength + tree.calcTreeCodelengthCost(tree.numTopModules());
  if (startFromLeafModules)
    Console::detail(1, "recursive: from {} sub modules on level {}, codelength {:g} + {:g} = {}", start.modules.size(), start.level, indexCodelength, codelength - indexCodelength, logText(codelength));
  else
    Console::detail(1, "recursive: from {} top modules, codelength {:g} + {:g} = {}", start.modules.size(), indexCodelength, codelength - indexCodelength, logText(codelength));

  std::vector<ModuleRecord> records(start.modules.size());
  tree.moduleTree().prepareSubModules();
  RecursiveSearch(search).search(start, records);

  tree.setHierarchicalCodelength(codelength);
  const unsigned int numLevels = addUpLevels(tree, start, records, progress);
  checkInvariants(tree, "the recursive search");
  progress.finish(FMT_STRING("{} levels, codelength {}"), numLevels, logText(tree.getHierarchicalCodelength()));
}

} // namespace infomap
