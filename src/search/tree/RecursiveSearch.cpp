/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RecursiveSearch.h"
#include "../../config/Config.h"
#include "../../core/InfoNode.h"
#include "../PartitionSearch.h"
#include "../RunControl.h"
#include "../SubModules.h"
#include "../PreferredLevels.h"
#include "../SearchInvariants.h"
#include "../SearchLog.h"
#include "../../utils/Console.h"
#include "../../utils/FaultInjection.h"
#include "../../utils/Log.h"
#include "../../utils/ThreadConfig.h"
#include "../../utils/format.h"

#include <algorithm>
#include <cstddef>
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
    std::vector<InfoNode*> modules;
    unsigned int level = 1; // Of the deepest
    double flow = 0.0;
    double codelength = 0.0;
  };

  ModulesToSearch topModules(InfoNode& root)
  {
    ModulesToSearch top;
    top.modules.reserve(root.childDegree());
    for (InfoNode& module : root) {
      top.modules.push_back(&module);
      top.flow += module.data.flow;
      top.codelength += module.codelength();
    }
    return top;
  }

  ModulesToSearch leafModules(InfoNode& root)
  {
    ModulesToSearch bottom;
    bottom.level = 0;
    const auto modules = root.modules();
    for (auto it = modules.begin(); it != modules.end(); ++it) {
      if (!it->isLeafModule())
        continue;
      bottom.modules.push_back(&*it);
      bottom.flow += it->data.flow;
      bottom.codelength += it->codelength();
      bottom.level = std::max(bottom.level, it.depth());
    }
    return bottom;
  }

  // The codelength that a search within a module gave its sub-modules, and a record for each
  void recordSubModules(ModuleRecord& record, PartitionTree& subTree)
  {
    record.leafCodelength = 0.0;
    record.moduleCodelength = subTree.getHierarchicalCodelength() - subTree.root().codelength();
    record.subModuleFlow = topModules(subTree.root()).flow;
    record.subModules.resize(subTree.numTopModules());
  }

  // The places of the modules with the largest first. The threads then do not wait for one of
  // them at the end.
  std::vector<std::size_t> orderLargestFirst(const std::vector<InfoNode*>& modules)
  {
    std::vector<std::size_t> order(modules.size());
    std::iota(order.begin(), order.end(), std::size_t { 0 });
    std::sort(order.begin(), order.end(), [&modules](std::size_t a, std::size_t b) {
      return modules[a]->data.flow > modules[b]->data.flow;
    });
    return order;
  }

  bool canHaveSubModules(const InfoNode& module, const SubModules& subModules)
  {
    // The last coarse-tuning searched the module too. If it kept the nodes together, so would this.
    return module.childDegree() > 2 && !subModules.keptWhole(module);
  }

#if INFOMAP_CHECK_INVARIANTS
  // The sub-modules were kept for the codelength that the search gave them, so they must price to
  // it in the tree
  void checkSubModules(const PartitionTree& tree, const InfoNode& module, const std::vector<InfoNode*>& subModules, double codelengthOfSearch)
  {
    double codelength = module.codelength();
    for (const InfoNode* subModule : subModules)
      codelength += tree.calcCodelength(*subModule);
    checkCodelength(tree, codelengthOfSearch, codelength, "keeping a sub-partition");
  }
#else
  void checkSubModules(const PartitionTree& /*tree*/, const InfoNode& /*module*/, const std::vector<InfoNode*>& /*subModules*/, double /*codelengthOfSearch*/) {}
#endif

  /**
   * Searches within modules, and within the modules that it finds there.
   *
   * The searches run as tasks side by side. Each task changes only its own module and record, and
   * reads the rest of the tree, so the search that has the tree is const here.
   */
  class RecursiveSearch {
  public:
    explicit RecursiveSearch(PartitionSearch& search) : m_search(search), m_tree(search.tree()), m_subModules(search.subModules()), m_config(search.getConfig()) {}

    void search(const ModulesToSearch& start, std::vector<ModuleRecord>& records) const;

  private:
    // Start the tasks of search() and wait for all of them to end
    void runPartitionTasks(const ModulesToSearch& start, const std::vector<std::size_t>& order, std::vector<ModuleRecord>& records) const;

    // Search within each module in the order given, each with its own record. Those with fewer
    // children than minChildDegree get no task of their own.
    void spawnPartitionTasks(const std::vector<InfoNode*>& modules, const std::vector<std::size_t>& order, unsigned int level, std::vector<ModuleRecord>& records, unsigned int minChildDegree) const noexcept;

    // The body of a task: partitionModule(), with any exception kept on the record
    void partitionModuleRecursively(InfoNode& module, unsigned int level, ModuleRecord& record) const noexcept;

    // Search for modules within a module, and then within those
    void partitionModule(InfoNode& module, unsigned int level, ModuleRecord& record) const;

    std::unique_ptr<PartitionSearch> searchWithin(InfoNode& module) const;

    bool isBetterWithSubModules(const InfoNode& module, const PartitionTree& subTree, unsigned int subModuleLevel) const;

    // Put the nodes of a module in new modules within it, as a search on them found. Returns those.
    std::vector<InfoNode*> moveIntoSubModules(InfoNode& module, std::unique_ptr<PartitionSearch> subSearch) const;

    const PartitionSearch& m_search;
    const PartitionTree& m_tree;
    SubModules& m_subModules; // Where the tasks note that of each leaf node
    const Config& m_config;
  };

  void RecursiveSearch::search(const ModulesToSearch& start, std::vector<ModuleRecord>& records) const
  {
    const bool shouldSilence = m_search.isMainSearch() && !Log::isThreadMuted();
    Log::ScopedSilentRestore restoreSilent(shouldSilence);
    if (shouldSilence)
      Log::setSilent(true);

    runPartitionTasks(start, orderLargestFirst(start.modules), records);

    restoreSilent.restore();
    rethrowFirstError(records);
    m_search.throwIfInterrupted();
  }

  // Every module is a task, which starts a task for each of the sub-modules it finds. The threads
  // then go on from the branches that are done to those that are not, and never wait for a level.
  // A search within a module takes its random numbers from the seed of the run, so what it finds
  // does not depend on the order.
  //
  // The order is given, as sorting takes memory and no exception may leave a parallel region.
  void RecursiveSearch::runPartitionTasks(const ModulesToSearch& start, const std::vector<std::size_t>& order, std::vector<ModuleRecord>& records) const
  {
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
  }

  // Does nothing but spawn, as test/tsan.supp hides what ThreadSanitizer reports in here
  void RecursiveSearch::spawnPartitionTasks(const std::vector<InfoNode*>& modules, const std::vector<std::size_t>& order, unsigned int level, std::vector<ModuleRecord>& records, unsigned int minChildDegree) const noexcept
  {
    const bool isShared = mayMakeTasks();
    for (const auto i : order) {
      // No exception may leave the task region, so search() throws after it
      if (m_search.isInterruptRequested())
        break;
      InfoNode* module = modules[i];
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

  void RecursiveSearch::partitionModuleRecursively(InfoNode& module, unsigned int level, ModuleRecord& record) const noexcept
  {
    try {
      partitionModule(module, level, record);
    } catch (const InterruptionError&) { // NOLINT(bugprone-empty-catch) -- search() throws it
    } catch (...) {
      record.error = std::current_exception();
    }
  }

  void RecursiveSearch::partitionModule(InfoNode& module, unsigned int level, ModuleRecord& record) const
  {
    module.setCodelength(m_tree.calcCodelength(module));
    record.leafCodelength = module.codelength();
    if (m_search.isInterruptRequested() || !canHaveSubModules(module, m_subModules))
      return;

    auto subSearch = searchWithin(module);
    // The two that are compared
    observeCodebook(m_tree, module, module.codelength(), "the module before a search within it");
    observeTree(subSearch->tree(), subSearch->tree().getHierarchicalCodelength(), "the search within a module");
    if (!isBetterWithSubModules(module, subSearch->tree(), level + 1)) {
      Console::detail(1, "leaving the module whole");
      return;
    }

    recordSubModules(record, subSearch->tree());
    const double codelengthOfSearch = subSearch->tree().getHierarchicalCodelength();
    // The search is freed here, and not when the recursion within its modules ends
    const auto subModules = moveIntoSubModules(module, std::move(subSearch));
    module.setCodelength(m_tree.calcCodelength(module));
    record.indexCodelength = module.codelength();
    checkSubModules(m_tree, module, subModules, codelengthOfSearch);

    spawnPartitionTasks(subModules, orderLargestFirst(subModules), level + 1, record.subModules, minChildDegreeForTask);
  }

  std::unique_ptr<PartitionSearch> RecursiveSearch::searchWithin(InfoNode& module) const
  {
    faultinjection::inject(faultinjection::Site::RecursiveSubNetwork);
    auto subSearch = m_search.makeSubSearch();
    subSearch->initSubNetwork(m_tree, module);
    // Two-level partition and super modules, without the recursion
    subSearch->getConfig().onlySuperModules = true;
    subSearch->run();
    return subSearch;
  }

  bool RecursiveSearch::isBetterWithSubModules(const InfoNode& module, const PartitionTree& subTree, unsigned int subModuleLevel) const
  {
    const unsigned int numSubModules = subTree.numTopModules();
    if (numSubModules == 1 || numSubModules == module.childDegree())
      return false;
    const double bias = m_config.twoLevel
        ? 0.0
        : prefLevelsBias(m_config.preferredNumberOfLevels, m_config.preferredNumberOfLevelsStrength, subModuleLevel);
    return subTree.getHierarchicalCodelength() < module.codelength() - m_config.minimumCodelengthImprovement + bias;
  }

  // New modules like the top modules of a tree, which get their place among them as index
  std::vector<NodePtr> makeModulesLike(PartitionTree& subTree)
  {
    // Not from the pool of the search with the tree, which the tasks cannot share. They are few.
    std::vector<NodePtr> modules;
    modules.reserve(subTree.numTopModules());
    for (InfoNode& found : subTree.root()) {
      found.index = static_cast<unsigned int>(modules.size());
      modules.push_back(InfoNode::newModule(found.flowData()));
      modules.back()->setCodelength(found.codelength());
      modules.back()->copyObjectiveData(found);
    }
    return modules;
  }

  // The leaf nodes of the search have to be copies of the nodes of the module, and in its top modules
  void requireSearchOf(const InfoNode& module, PartitionTree& subTree)
  {
    const auto& copies = subTree.leafNodes();
    if (copies.size() != module.childDegree())
      throw std::logic_error("RecursiveSearch::moveIntoSubModules(): the search has another number of leaf nodes than the module has nodes");
    for (const InfoNode* copy : copies) {
      if (copy->parent()->parent() != &subTree.root())
        throw std::logic_error("RecursiveSearch::moveIntoSubModules(): a leaf node of the search is not in one of its top modules");
    }
  }

  // Everything that can throw runs before the module lets go of its nodes, so that a failure leaves
  // the tree as it was and frees what was made.
  std::vector<InfoNode*> RecursiveSearch::moveIntoSubModules(InfoNode& module, std::unique_ptr<PartitionSearch> subSearch) const
  {
    auto newModules = makeModulesLike(subSearch->tree());
    std::vector<InfoNode*> subModules;
    subModules.reserve(newModules.size());
    for (const auto& newModule : newModules)
      subModules.push_back(newModule.get());
    requireSearchOf(module, subSearch->tree());
    faultinjection::inject(faultinjection::Site::RecursiveMaterialize);

    // The copies are in the same order as the nodes
    const auto& copies = subSearch->tree().leafNodes();
    auto nodes = module.takeChildren();
    for (std::size_t i = 0; i < nodes.size(); ++i) {
      InfoNode& node = subModules[copies[i]->parent()->index]->addChild(std::move(nodes[i]));
      m_subModules.copy(node, subSearch->subModules(), *copies[i]);
    }
    for (auto& newModule : newModules)
      module.addChild(std::move(newModule));
    return subModules;
  }

  ModuleRecord sumOf(const std::vector<const ModuleRecord*>& records)
  {
    ModuleRecord sum;
    for (const auto* record : records) {
      sum.indexCodelength += record->indexCodelength;
      sum.moduleCodelength += record->moduleCodelength;
      sum.leafCodelength += record->leafCodelength;
      sum.subModuleFlow += record->subModuleFlow;
    }
    return sum;
  }

  std::vector<const ModuleRecord*> subModulesOf(const std::vector<const ModuleRecord*>& records)
  {
    std::vector<const ModuleRecord*> subModules;
    for (const auto* record : records) {
      for (const auto& subModule : record->subModules)
        subModules.push_back(&subModule);
    }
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
      const ModuleRecord sum = sumOf(onLevel);
      settledCodelength += sum.indexCodelength + sum.leafCodelength;
      const double codelength = settledCodelength + sum.moduleCodelength;
      progress.addStep(tree.getHierarchicalCodelength(), codelength);
      progress.update(FMT_STRING("{} levels · codelength {}"), level, logText(codelength));
      Console::detail(1, "level {}: {} modules ({:g}% flow) {} codelength {:.6g} + {:.6g} (+{:.6g} to improve) = {} bits", level, onLevel.size(), flow * 100, Console::arrow(), sum.indexCodelength, sum.leafCodelength, sum.moduleCodelength, logText(codelength));

      tree.setHierarchicalCodelength(codelength);
      flow = sum.subModuleFlow;
      onLevel = subModulesOf(onLevel);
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
  const std::string from = startFromLeafModules ? fmt::format(FMT_STRING("sub modules on level {}"), start.level) : "top modules";
  Console::detail(1, "recursive: from {} {}, codelength {:g} + {:g} = {}", start.modules.size(), from, indexCodelength, codelength - indexCodelength, logText(codelength));

  std::vector<ModuleRecord> records(start.modules.size());
  search.subModules().prepare(tree.numLeafNodes());
  RecursiveSearch(search).search(start, records);
  search.subModules() = {};

  tree.setHierarchicalCodelength(codelength);
  const unsigned int numLevels = addUpLevels(tree, start, records, progress);
  checkInvariants(tree, "the recursive search");
  observeTree(tree, tree.getHierarchicalCodelength(), "the recursive search");
  progress.finish(FMT_STRING("{} levels, codelength {}"), numLevels, logText(tree.getHierarchicalCodelength()));
}

} // namespace infomap
