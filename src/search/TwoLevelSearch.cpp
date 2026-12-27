/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionSearch.h"
#include "SearchLog.h"
#include "../io/InfomapError.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/format.h"
#include "../utils/formatters.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <exception>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

namespace {
  // The index of each child of the modules, module by module. The children of a module are
  // a linked list through memory, so the processor waits for one before it can ask for the
  // next. Following the lists of several modules in turn has it wait for them together.
  void listChildIndices(const std::vector<InfoNode*>& modules, std::vector<unsigned int>& indices)
  {
    struct Lane {
      const InfoNode* node;
      unsigned int place;
    };
    constexpr unsigned int maxLanes = 16;
    std::array<Lane, maxLanes> lanes;
    unsigned int numLanes = 0;
    unsigned int nextPlace = 0;
    auto nextModule = modules.cbegin();
    const auto startModule = [&](Lane& lane) {
      while (nextModule != modules.cend()) {
        const InfoNode& module = **nextModule++;
        lane = { module.firstChild, nextPlace };
        nextPlace += module.childDegree();
        if (lane.node != nullptr) {
          lane.node->prefetchAll();
          return true;
        }
      }
      return false;
    };
    while (numLanes < maxLanes && startModule(lanes[numLanes]))
      ++numLanes;
    while (numLanes > 0) {
      for (unsigned int i = 0; i < numLanes;) {
        Lane& lane = lanes[i];
        indices[lane.place++] = lane.node->index;
        lane.node = lane.node->next;
        if (lane.node != nullptr)
          lane.node->prefetchAll();
        else if (!startModule(lane)) {
          lane = lanes[--numLanes];
          continue;
        }
        ++i;
      }
    }
  }

  // Above this many nodes, the first ones asked for can be gone from the cache when they are read
  constexpr unsigned int maxNodesToPrefetch = 4096;
} // namespace

void PartitionSearch::partition()
{
  std::vector<std::string> prettyCompression;
  Console().section("Optimization");
  auto progress = Console().progress("Two-level");
  progress.update("working…");
  double initialCodelength = m_oneLevelCodelength;
  double oldCodelength = initialCodelength;

  m_tuneIterationIndex = 0;
  m_haveSuperModuleSearch = false;
  m_fineTuned = {};
  m_searchedModules = {};
  // A single node is never moved, so findTopModulesRepeatedly never initialises the
  // objective's terms for it, and the run reported 0 instead of the codelength of the
  // tree it returns, including the term for the number of modules.
  // It also never reaches consolidateModules, so the node stayed a child of the root
  // while every node of a larger network ends in a module of its own, which is also
  // how its tree reads back. Consolidating gives it that module.
  if (numTopModules() == 1 && !haveModules()) {
    setActiveNetworkFromLeafs();
    initActivePartition();
    consolidateModules(false);
  }
  if (m_config.multilayerLayerwiseStart && m_ownVirtualLeafEdges != nullptr && !haveModules())
    findTopModulesWithinLayers();
  findTopModulesRepeatedly(m_config.levelAggregationLimit);

  double newCodelength = getCodelength();
  double compression = oldCodelength < 1e-16 ? 0.0 : (oldCodelength - newCodelength) / oldCodelength;
  prettyCompression.push_back(logPercent(compression * 100));
  oldCodelength = newCodelength;
  if (isLogVisible())
    progress.update(fmt::format(FMT_STRING("working… codelength {} · {} modules"), logText(getCodelength()), numTopModules()));

  bool doFineTune = true;
  bool coarseTuned = false;
  while (numTopModules() > 1 && (m_tuneIterationIndex + 1) != m_config.tuneIterationLimit) {
    ++m_tuneIterationIndex;
    if (doFineTune) {
      Log(3) << "\n";
      unsigned int numEffectiveLoops = fineTune();
      if (numEffectiveLoops > 0) {
        Console::detail(1, 3, "fine-tune: done in {} effective loops {} codelength {}, {} modules", numEffectiveLoops, Console::arrow(), codelengthText(), numTopModules());
        // Continue to merge fine-tuned modules
        findTopModulesRepeatedly(m_config.levelAggregationLimit);
      } else {
        Console::detail(1, 3, "fine-tune: no improvement");
      }
    } else {
      coarseTuned = true;
      if (!m_config.noCoarseTune) {
        Log(3) << "\n";
        unsigned int numEffectiveLoops = coarseTune();
        if (numEffectiveLoops > 0) {
          Console::detail(1, 3, "coarse-tune: done in {} effective loops {} codelength {}, {} modules", numEffectiveLoops, Console::arrow(), codelengthText(), numTopModules());
          // Continue to merge fine-tuned modules
          findTopModulesRepeatedly(m_config.levelAggregationLimit);
        } else {
          Console::detail(1, 3, "coarse-tune: no improvement");
        }
      }
    }
    newCodelength = getCodelength();
    compression = oldCodelength < 1e-16 ? 0.0 : (oldCodelength - newCodelength) / oldCodelength;
    bool isImprovement = newCodelength <= oldCodelength - m_config.minimumCodelengthImprovement && newCodelength < oldCodelength - initialCodelength * m_config.minimumRelativeTuneIterationImprovement;
    if (isImprovement) {
      oldCodelength = newCodelength;
    } else if (coarseTuned) {
      // Neither fine-tuning nor coarse-tuning shortens the code any more
      if (!isMainSearch() || mergeSuperModules() == 0)
        break;
      // Tuning starts over from the merged modules
      newCodelength = getCodelength();
      compression = oldCodelength < 1e-16 ? 0.0 : (oldCodelength - newCodelength) / oldCodelength;
      oldCodelength = newCodelength;
      coarseTuned = false;
      doFineTune = false; // Flipped below, so fine-tune next
    }
    prettyCompression.push_back(logPercent(compression * 100));
    if (isLogVisible())
      progress.update(fmt::format(FMT_STRING("working… codelength {} · {} modules"), logText(getCodelength()), numTopModules()));
    doFineTune = !doFineTune;
  }

  m_fineTuned = {};
  storeSubModules();
  m_searchedModules = {};

  std::string nonTrivialSummary;
  if (m_numNonTrivialTopModules != numTopModules())
    nonTrivialSummary = fmt::format(FMT_STRING(" ({} non-trivial)"), m_numNonTrivialTopModules);
  if (isLogVisible())
    progress.finish(fmt::format(FMT_STRING("{} {} codelength {}, {} modules{}"), compressionSummary(prettyCompression), Console::arrow(), logText(getCodelength()), numTopModules(), nonTrivialSummary));
#if INFOMAP_CHECK_INVARIANTS
  checkPartitionCodelength();
#endif
  const bool regularizedPriorOnly = m_config.usesRegularizedFlow() && !m_networkHasLinks;
  double oneModuleCodelength = getOneLevelCodelength();
  // Modules of single nodes score 0 on the meta-data term, so a meta-data run can end
  // with only those, above the one-level codelength. On the map term they often
  // tie with one module up to rounding, so only a margin beyond that counts.
  const bool metaSingletonsAboveOneModule = isMainSearch() && m_config.haveMetaData() && getCodelength() > oneModuleCodelength + m_config.minimumCodelengthImprovement;
  if (!m_config.preferModularSolution && m_config.preferredNumberOfModules == 0 && (haveNonTrivialModules() || regularizedPriorOnly || metaSingletonsAboveOneModule) && getCodelength() > oneModuleCodelength) {
    Console::detail(1, "worse codelength than one-level, putting all nodes in one module");

    // Create new single module between modules and root
    auto& module = m_root.replaceChildrenWithOneNode();
    // TODO: Extract copying from root and resetting index to a method, also copy metadata?
    module.data = m_root.data;
    module.physicalNodes = m_root.physicalNodes;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    module.lossyEntropy = m_root.lossyEntropy;
    module.lossyFlowLogFlow = m_root.lossyFlowLogFlow;
#endif
    module.index = 0;
    for (auto& node : module) {
      node.index = 0;
    }
    module.codelength = oneModuleCodelength;
    m_hierarchicalCodelength = oneModuleCodelength;
    // calcCodelengthOnTree(m_root, true);
    m_root.codelength = 0.0;
    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

    // The objective still holds the discarded partition's terms, which the run reports as
    // its index and meta-data codelengths. With one trial no best-tree restore rebuilds
    // them, so move the objective to one module too. Callers of a sub-search read only
    // its tree and codelengths.
    if (isMainSearch()) {
      setActiveNetworkFromLeafs();
      initPartitionFrom(std::vector<unsigned int>(numLeafNodes(), 0));
    }

  } else {
    // Set consolidated cluster index on nodes and modules, and calculate the codelength of
    // each module
    if (indexTwoLevelTree()) {
      for (auto& module : m_root)
        module.codelength = calcCodelength(module);
    } else {
      for (auto clusterIt = m_root.begin_tree(); !clusterIt.isEnd(); ++clusterIt) {
        clusterIt->index = clusterIt.moduleIndex();
      }
      calcCodelengthOnTree(m_root, false);
    }
    m_root.codelength = getIndexCodelength();
    m_hierarchicalCodelength = getCodelength();
  }

  checkInvariants(m_root, "the two-level partition");
}

SweepRules PartitionSearch::sweepRules()
{
  SweepRules rules;
  rules.maxSweeps = m_config.coreLoopLimit;
  constexpr unsigned int minRandomLimit = 2;
  if (m_config.randomizeCoreLoopLimit && m_config.coreLoopLimit >= minRandomLimit)
    rules.maxSweeps = m_rand.randInt(minRandomLimit, m_config.coreLoopLimit);
  if (m_aggregationLevel > 0)
    rules.maxSweeps = 20;

  // In the first sweeps of a search that tunes afterwards. The merges that follow move what is
  // left over in whole modules, and tuning goes back to the nodes, so sweeping on here gains
  // less than it costs.
  if (isFirstLoop() && m_config.tuneIterationLimit != 1) {
    rules.joinedNodesStayAtFirst = true;
    // State networks do not gain on average from moving joined nodes again, and single ones get
    // longer codes, so there they stay in every sweep.
    if (m_config.haveMemory() && !m_config.isMultilayerNetwork())
      rules.joinedNodesAlwaysStay = true;
    else
      rules.maxSweeps = std::min(rules.maxSweeps, 4u);
  }

  // Only when fine-tuning leaf nodes in the modules of a finished pass: starting one from the
  // immature partition of the first pass can sweep the whole network into one module.
  rules.mayStartNoiseModule = isFullNetwork() && m_tuneIterationIndex > 0 && activeNetwork().size() == numLeafNodes();
  return rules;
}

void PartitionSearch::findTopModulesRepeatedly(unsigned int maxLevels)
{
  std::vector<std::string> passList; // "<nodes>*<loops>" per aggregation pass, for the -v trace
  Log(3).print("\nIteration {}:\n", m_tuneIterationIndex + 1);
  // Modules from a cluster file or an initial partition take the place of the modules that
  // the first pass over the leaf nodes would have built, so moving them is a merge level: no
  // first-loop rule, and the merge levels' pass limit. Only singleton start modules are leaves.
  const bool startsFromGivenModules = m_tuneIterationIndex == 0 && isMainSearch() && haveModules() && numTopModules() < numLeafNodes();
  m_aggregationLevel = startsFromGivenModules ? 1 : 0;
  unsigned int numLevelsConsolidated = depthOfFirstLeaf() - 1;
  bool isFirstPass = true;
  if (maxLevels == 0)
    maxLevels = std::numeric_limits<unsigned int>::max();

  std::string initialCodelength;

  // Reapply core algorithm on modular network, replacing modules with super modules
  while (numTopModules() > 1 && numLevelsConsolidated != maxLevels) {
    if (haveModules())
      setActiveNetworkFromChildrenOfRoot();
    else
      setActiveNetworkFromLeafs();
    initActivePartition();
    if (isFirstPass) {
      initialCodelength = codelengthText();
      isFirstPass = false;
    }

    const auto numActiveBeforeMove = activeNetwork().size();
    Log(3).print("Level {} (codelength: {}): Moving {} nodes... ", numLevelsConsolidated + 1, codelengthText(), activeNetwork().size()) << std::flush;
    // Core loop, merging modules
    unsigned int numOptimizationLoops = optimizeActiveNetwork();

    if (isLogVisible())
      passList.push_back(fmt::format(FMT_STRING("{}*{}"), numActiveBeforeMove, numOptimizationLoops));
    Log(3).print("done! -> codelength {} in {} modules.\n", codelengthText(), numActiveModules());

    // If no improvement, revert codelength terms to the last consolidated state. A pass that
    // merges nothing leaves the partition as it was, but rescoring it can shave a few ULPs off
    // the codelength, which would count as an improvement and buy another identical pass.
    // Metadata rescoring can drift down indefinitely, so such a pass always ends here.
    const bool mergedNothing = numActiveModules() == numActiveBeforeMove;
    // A merge level that puts every module of the main search in one module would end the
    // search: the tune iterations only run on two or more modules. On networks with a few
    // large groups and heavy mixing, one module is shorter than the modules this level
    // starts from but longer than the groups, which tuning those modules can reach. So the
    // main search keeps the modules, unless they are all single nodes, and tunes on. The
    // end of partition() still returns one module if that is shorter.
    const bool collapsedToOneModule = isMainSearch() && numActiveModules() == 1 && numTopModules() < numLeafNodes();
    if (haveModules() && restoreConsolidatedOptimizationPointIfNoImprovement(mergedNothing || collapsedToOneModule)) {
      Log(3).print("-> Restored to codelength {} in {} modules.\n", codelengthText(), numTopModules());
      break;
    }

    // Consolidate modules
    bool replaceExistingModules = haveModules();
    consolidateModules(replaceExistingModules);
    checkInvariants(m_root, "consolidating modules");
    ++numLevelsConsolidated;
    ++m_aggregationLevel;
  }
  m_aggregationLevel = 0;
  gatherTopModules();

  m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

  Console::detail(1, 2, "iter {}: codelength {} {} {}, {} modules ({} non-trivial); passes ({}*loops): {}", m_tuneIterationIndex + 1, initialCodelength, Console::arrow(), codelengthText(), numTopModules(), m_numNonTrivialTopModules, "nodes", io::stringify(passList, ", "));
}

void PartitionSearch::gatherTopModules()
{
  constexpr std::size_t minFreeNodes = 10000;
  if (m_nodePool.freeCount() < std::max<std::size_t>(minFreeNodes, numLeafNodes() / 8) || !haveModules())
    return;
  std::vector<InfoNode*> modules;
  modules.reserve(numTopModules());
  for (InfoNode& module : m_root) {
    module.index = static_cast<unsigned int>(modules.size());
    modules.push_back(&module);
  }
  m_nodePool.startChunk(modules.size());
  std::vector<InfoNode*> oldModules = modules;
  for (auto& module : modules) {
    InfoNode& old = *module;
    module = m_nodePool.allocInNewChunk();
    module->m_pool = &m_nodePool;
    old.moveTo(*module);
  }
  // The old nodes still hold the index that their neighbours need
  for (InfoNode* module : modules) {
    for (auto& e : module->outEdges())
      e.neighbour = modules[e.neighbour->index];
    for (auto& e : module->inEdges())
      e.neighbour = modules[e.neighbour->index];
  }
  for (InfoNode* module : oldModules)
    m_nodePool.free(module);
  m_nodePool.releaseEmptyChunks();
  setActiveNetworkFromChildrenOfRoot();
}

// The first part of a search with --multilayer-layerwise-start: find modules as
// findTopModulesRepeatedly() does, but let a node join the modules of its own layer only.
//
// A state node has links to its own layer, which are its intra-layer links, and by
// relaxation to the other layers of its physical node. While every module lies within one
// layer, all flow between a node and a module of its layer is on the intra-layer links, so
// they price a move exactly: every other link leaves the node's module before the move and
// after it, and that flow is in the node's enter and exit flow already. A sweep then reads
// the intra-layer links instead of that many links times the number of layers.
//
// The modules found have the edges of their layers only. They are built again from the
// leaf nodes with all edges, for the search to go on from them across the layers.
void PartitionSearch::findTopModulesWithinLayers()
{
  struct WithinLayers {
    explicit WithinLayers(bool& flag) : m_flag(flag) { m_flag = true; }
    ~WithinLayers() { m_flag = false; }
    WithinLayers(const WithinLayers&) = delete;
    WithinLayers& operator=(const WithinLayers&) = delete;
    bool& m_flag;
  };
  {
    WithinLayers withinLayers(m_searchesWithinLayers);
    findTopModulesRepeatedly(m_config.levelAggregationLimit);
  }
  Console::detail(1, 2, "within the layers: codelength {}, {} modules", io::stringify(objective()), numTopModules());

#if INFOMAP_CHECK_INVARIANTS
  const double codelengthWithinLayers = getCodelength();
#endif
  moveLeafNodesToTopModules();
#if INFOMAP_CHECK_INVARIANTS
  // The same modules, now priced on all edges
  checkCodelength(codelengthWithinLayers, getCodelength(), "the search within the layers");
#endif
  removeTopModulesOfLeafNodes();
  consolidateModules(false);
  checkInvariants(m_root, "the search within the layers");
}

void PartitionSearch::moveLeafNodesToTopModules()
{
  setActiveNetworkFromLeafs();

  // Make sure module nodes have correct index //TODO: Assume always correct here?
  unsigned int moduleIndex = 0;
  std::vector<FlowData> moduleFlow;
  moduleFlow.reserve(numTopModules());
  for (auto& module : m_root) {
    module.index = moduleIndex++;
    moduleFlow.push_back(module.data);
  }

  // Put leaf modules in existing modules
  std::vector<unsigned int> modules(numLeafNodes());
  for (unsigned int i = 0; i < numLeafNodes(); ++i) {
    modules[i] = m_leafNodes[i]->parent->index;
  }
  initPartitionFrom(modules, moduleFlow);
}

bool PartitionSearch::indexTwoLevelTree() noexcept
{
  unsigned int moduleIndex = 0;
  for (auto& module : m_root)
    module.index = moduleIndex++;
  m_root.index = 0;
  for (InfoNode* leaf : m_leafNodes) {
    if (leaf->parent->parent != &m_root)
      return false;
    leaf->index = leaf->parent->index;
  }
  return true;
}

void PartitionSearch::removeTopModulesOfLeafNodes() noexcept
{
  for (InfoNode* leaf : m_leafNodes)
    leaf->parent = &m_root;
  for (InfoNode* module = m_root.firstChild; module != nullptr;) {
    InfoNode* next = module->next;
    module->destroyLifted();
    module = next;
  }
  m_root.releaseChildren();
}

unsigned int PartitionSearch::fineTune()
{
  if (depthOfFirstLeaf() != 2)
    throw std::logic_error("PartitionSearch::fineTune() called but the tree is not two-level");

  moveLeafNodesToTopModules();

  Log(3).print(" -> moved to codelength {} in {} existing modules. Try tuning...\n", codelengthText(), numActiveModules());

  // Continue to optimize from there to tune leaf nodes
  std::vector<unsigned int> modules(numLeafNodes());
  const auto readModules = [&]() {
    for (unsigned int i = 0; i < numLeafNodes(); ++i)
      modules[i] = m_leafNodes[i]->index;
  };
  readModules();
  leaveOutSettledLeafs(modules);
  unsigned int numEffectiveLoops = optimizeActiveNetwork();
  readModules();
  m_fineTuned.modules.store(std::move(modules));
  m_fineTuned.isUnsettled = m_optimizer->nodesToVisit();
  if (numEffectiveLoops == 0) {
    restoreConsolidatedOptimizationPointIfNoImprovement();
    Log(4) << "Fine-tune didn't improve solution, restoring last.\n";
  } else {
    // Delete existing modules and consolidate fine-tuned modules
    removeTopModulesOfLeafNodes();
    consolidateModules(false);
    checkInvariants(m_root, "fine-tuning");
    Log(4).print("Fine-tune done in {} effective loops to codelength {} in {} modules.\n", numEffectiveLoops, codelengthText(), numTopModules());
  }

  return numEffectiveLoops;
}

void PartitionSearch::leaveOutSettledLeafs(const std::vector<unsigned int>& modules)
{
  if (m_fineTuned.modules.empty())
    return;
  const auto sameModules = m_fineTuned.modules.findSameModules(modules);
  const auto isChanged = [&](unsigned int module) { return sameModules[module] == ModuleSnapshot::none(); };
  const auto isBesideChanged = [&](InfoNode::edge_iterator_wrapper edges) {
    return std::any_of(edges.begin(), edges.end(), [&](const InfoEdge& e) { return isChanged(e.neighbour->index); });
  };
  EdgeScratch edgeScratch;
  std::vector<bool> toVisit(numLeafNodes());
  for (unsigned int i = 0; i < numLeafNodes(); ++i) {
    InfoNode& leaf = *m_leafNodes[i];
    toVisit[i] = isChanged(modules[i]) || m_fineTuned.isUnsettled[i]
        || isBesideChanged(outEdges(leaf, edgeScratch)) || isBesideChanged(inEdges(leaf, edgeScratch));
  }
  m_optimizer->setNodesToVisit(toVisit);
}

unsigned int PartitionSearch::coarseTune()
{
  if (depthOfFirstLeaf() != 2)
    throw std::logic_error("PartitionSearch::coarseTune() called but the tree is not two-level");

  Log(4) << "Coarse-tune...\nPartition each module in sub-modules for coarse tune...\n";

  Log::ScopedMute muteNestedMainRun(isMainSearch());

  // Search each module on its own, the largest first, shared between threads. A sub-search
  // seeds itself from the config, so what it finds does not depend on the order.
  std::vector<InfoNode*> modules;
  modules.reserve(numTopModules());
  for (auto& module : m_root)
    modules.push_back(&module);

  // The modules as they are now, for this coarse-tuning and the next
  for (unsigned int i = 0; i < numLeafNodes(); ++i)
    m_leafNodes[i]->index = i;
  SearchedModules searched;
  searched.modules.reserve(modules.size());
  unsigned int numLeavesListed = 0;
  for (const auto* module : modules) {
    searched.modules.push_back({ numLeavesListed, module->childDegree(), 1, module->data });
    numLeavesListed += module->childDegree();
  }
  searched.leaves.resize(numLeavesListed);
  listChildIndices(modules, searched.leaves);
  searched.subModules.assign(numLeavesListed, 0);

  // Tuning leaves many modules as they were, and those have the same sub-modules as last time
  auto searchOrder = reuseSubModules(modules, searched);
  std::sort(searchOrder.begin(), searchOrder.end(), [&searched](unsigned int a, unsigned int b) {
    const auto degreeA = searched.modules[a].size;
    const auto degreeB = searched.modules[b].size;
    return degreeA > degreeB || (degreeA == degreeB && a < b);
  });

  std::vector<std::exception_ptr> errors(modules.size());
  const bool isMain = isMainSearch();
  const int numSearches = static_cast<int>(searchOrder.size());
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 1) if (isMain && !omp_in_parallel())
#endif
  for (int i = 0; i < numSearches; ++i) {
    // No exception may leave the parallel region: the first is rethrown after it.
    const auto moduleIndex = searchOrder[static_cast<std::size_t>(i)];
    try {
      if (isInterruptRequested())
        continue;
#ifdef _OPENMP
      recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#endif
      Log::ScopedMute muteWorker(isMain);
      auto& module = searched.modules[moduleIndex];
      // The search starts by reading the nodes one after the other along the list of
      // siblings, each from another place in memory. Ask for them all at once instead.
      if (module.size <= maxNodesToPrefetch) {
        const auto* leaves = &searched.leaves[module.start];
        for (unsigned int k = 0; k < module.size; ++k)
          m_leafNodes[leaves[k]]->prefetchAll();
        for (unsigned int k = 0; k < module.size; ++k)
          m_leafNodes[leaves[k]]->prefetchEdges();
      }
      module.numSubModules = findSubModules(*modules[moduleIndex], &searched.subModules[module.start]);
    } catch (...) {
      errors[moduleIndex] = std::current_exception();
    }
  }
  m_control.throwIfInterrupted();
  for (const auto& error : errors) {
    if (error)
      std::rethrow_exception(error);
  }

  // Number the sub-modules over all modules
  std::vector<unsigned int> subModules(numLeafNodes());
  unsigned int moduleIndexOffset = 0;
  for (const auto& module : searched.modules) {
    for (unsigned int k = module.start; k < module.start + module.size; ++k)
      subModules[searched.leaves[k]] = searched.subModules[k] + moduleIndexOffset;
    moduleIndexOffset += module.numSubModules;
  }
  m_searchedModules = std::move(searched);

  // Put leaf modules in the calculated sub-modules
  Log(4).print("Move leaf nodes to {} sub-modules... \n", moduleIndexOffset);
  setActiveNetworkFromLeafs();
  initPartitionFrom(subModules);

  Log(4).print("Moved to {} modules...\n", numActiveModules());

  // Replace existing modules but store that structure on the sub-modules
  consolidateModules(true);

  Log(4).print("Consolidated {} sub-modules to codelength {}\n", numTopModules(), codelengthText());

  Log(4) << "Move sub-modules to former modular structure... \n";
  // Put sub-modules in the former modular structure
  std::vector<unsigned int> formerModules(numTopModules());
  std::vector<FlowData> formerModuleFlow;
  formerModuleFlow.reserve(m_searchedModules.modules.size());
  for (const auto& module : m_searchedModules.modules)
    formerModuleFlow.push_back(module.data);
  unsigned int iModule = 0;
  for (auto& subModule : m_root) {
    formerModules[iModule++] = subModule.index;
  }

  setActiveNetworkFromChildrenOfRoot();
  initPartitionFrom(formerModules, formerModuleFlow);

  Log(4).print("Tune sub-modules from codelength {} in {} modules... \n", codelengthText(), numActiveModules());
  const double formerCodelength = getCodelength();
  // Continue to optimize from there to tune sub-modules
  unsigned int numEffectiveLoops = optimizeActiveNetwork();
  Log(4).print("Tuned sub-modules in {} effective loops to codelength {} in {} modules.\n", numEffectiveLoops, codelengthText(), numActiveModules());
  // A loop that doesn't shorten the code has still moved sub-modules, and can lengthen it
  // by more than the loops before it gained.
  if (numEffectiveLoops == 0 || getCodelength() > formerCodelength) {
    numEffectiveLoops = 0;
    initPartitionFrom(formerModules, formerModuleFlow);
    Log(4) << "Coarse-tune didn't improve solution, restoring last.\n";
  }
  consolidateModules(true);
  checkInvariants(m_root, "coarse-tuning");
  Log(4).print("Consolidated tuned sub-modules to codelength {} in {} modules.\n", codelengthText(), numTopModules());
  return numEffectiveLoops;
}

std::vector<unsigned int> PartitionSearch::reuseSubModules(const std::vector<InfoNode*>& modules, SearchedModules& searched)
{
  const auto last = std::move(m_searchedModules);
  m_searchedModules = {};
  std::vector<const SearchedModules::Module*> lastModuleOfLeaf(last.leaves.size(), nullptr);
  for (const auto& module : last.modules) {
    for (unsigned int k = module.start; k < module.start + module.size; ++k)
      lastModuleOfLeaf[last.leaves[k]] = &module;
  }

  const auto findLast = [&](const SearchedModules::Module& module) -> const SearchedModules::Module* {
    // With an engine of the host, a search from the same start can draw other numbers
    if (last.modules.empty() || m_rand.hasCustomEngine())
      return nullptr;
    const auto leaves = searched.leaves.cbegin() + module.start;
    const auto* lastModule = lastModuleOfLeaf[*leaves];
    // A search depends on the leaf nodes, their order and the flow of the module, which is a
    // running sum: another way to the same leaf nodes can have rounded it differently
    if (lastModule->size != module.size || std::memcmp(&lastModule->data, &module.data, sizeof(FlowData)) != 0
        || !std::equal(leaves, leaves + module.size, last.leaves.cbegin() + lastModule->start))
      return nullptr;
    return lastModule;
  };

  std::vector<unsigned int> toSearch;
  for (unsigned int i = 0; i < modules.size(); ++i) {
    auto& module = searched.modules[i];
    // Don't search for sub-modules in too small modules, which are one sub-module of index 0
    if (module.size < 2)
      continue;
    const auto* lastModule = findLast(module);
    if (lastModule == nullptr) {
      toSearch.push_back(i);
      continue;
    }
    module.numSubModules = lastModule->numSubModules;
    const auto lastSubModules = last.subModules.cbegin() + lastModule->start;
    std::copy(lastSubModules, lastSubModules + module.size, searched.subModules.begin() + module.start);
#if INFOMAP_CHECK_INVARIANTS
    std::vector<unsigned int> subModules(module.size);
    if (findSubModules(*modules[i], subModules.data()) != module.numSubModules)
      throw InfomapError(ExitCode::InternalError, "A module searched again has another number of sub-modules than the ones reused");
    if (!std::equal(subModules.cbegin(), subModules.cend(), lastSubModules))
      throw InfomapError(ExitCode::InternalError, "A module searched again has other sub-modules than the ones reused");
#endif
  }
  return toSearch;
}

unsigned int PartitionSearch::findSubModules(InfoNode& module, unsigned int* subModules) const
{
  const auto search = makeCoarseTuneSearch(module);
  search->initNetwork(module);
  search->run();

  for (const auto* leaf : search->leafNodes())
    *subModules++ = leaf->index;
  return search->numTopModules();
}

void PartitionSearch::storeSubModules()
{
  for (InfoNode* leaf : m_leafNodes)
    leaf->subModule = InfoNode::noSubModule;
  unsigned int moduleIndexOffset = 0;
  for (const auto& module : m_searchedModules.modules) {
    for (unsigned int k = module.start; k < module.start + module.size; ++k)
      m_leafNodes[m_searchedModules.leaves[k]]->subModule = m_searchedModules.subModules[k] + moduleIndexOffset;
    moduleIndexOffset += module.numSubModules;
  }
}

// Fine-tuning and coarse-tuning move one node or one sub-module at a time, and the merge
// levels one module at a time. All of them stop where no single move shortens the code,
// also when putting several modules together at once would: pieces of one large sparse
// group each lose by joining a single other piece and gain by all joining. The super-module
// search sees that structure, since it searches the network of modules for an index
// codebook above them. Here its super modules are only candidates: each is priced as one
// module of the two-level code, and kept if that code gets shorter.
unsigned int PartitionSearch::mergeSuperModules()
{
  if (depthOfFirstLeaf() != 2)
    throw std::logic_error("PartitionSearch::mergeSuperModules() called but the tree is not two-level");

  // Two modules can only merge into one, which the one-level codelength already covers
  const unsigned int numModules = numTopModules();
  if (numModules < 3)
    return 0;

  // A multilevel search starts its super levels from this search if nothing merges here:
  // the modules are then the ones it would search again, with the same result. A two-level
  // search has no super levels, so its search leaves out the modules without links to
  // other modules, which are most of the modules in a network of many small components.
  m_superModuleSearch = searchSuperModules(m_config.twoLevel);
  m_haveSuperModuleSearch = !m_config.twoLevel;
  const auto& superModules = m_superModuleSearch.superModules;
  const unsigned int numSuperModules = m_superModuleSearch.numSuperModules;
  if (numSuperModules == 1 || numSuperModules == numModules) {
    Console::detail(1, 3, "super-merge: no non-trivial super modules found");
    return 0;
  }

  setActiveNetworkFromChildrenOfRoot();
  initActivePartition();
  const double codelengthBefore = getCodelength();
  // A multilevel search can instead keep the modules and put the super module above them
  // as a level of the hierarchy, which it tries next. There the merge is only for a super
  // module that codes shorter as one module than as its modules with an index codebook
  // above them: once some super modules are merged, the search for that level may no
  // longer find the others.
  const unsigned int numMerged = m_optimizer->mergeActiveNodeGroups(superModules, m_config.twoLevel ? nullptr : &m_superModuleSearch.superModuleCodelengths);
  // Tuning starts over after a merge, so the merges together must gain what a tune iteration
  // must gain to count as an improvement. Below that the search ends with the modules it has.
  const bool isImprovement = numMerged > 0 && getCodelength() < codelengthBefore - m_oneLevelCodelength * m_config.minimumRelativeTuneIterationImprovement;
  if (!isImprovement) {
    if (numMerged > 0)
      initActivePartition();
    restoreConsolidatedOptimizationPointIfNoImprovement(true);
    Console::detail(1, 3, "super-merge: no improvement from {} super modules", numSuperModules);
    return 0;
  }
  m_haveSuperModuleSearch = false;

  // Apply the kept merges to a fresh partition, so that the codelength terms carry no
  // rounding from the merges that were tried and undone.
  std::vector<unsigned int> modules(numModules);
  for (unsigned int i = 0; i < numModules; ++i)
    modules[i] = activeNetwork()[i]->index;
  initPartitionFrom(modules);
  consolidateModules(true);
  checkInvariants(m_root, "merging super modules");
  m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
  Console::detail(1, 3, "super-merge: merged the modules of {} super modules {} codelength {}, {} modules", numMerged, Console::arrow(), codelengthText(), numTopModules());
  return numMerged;
}

PartitionSearch::SuperModuleSearch PartitionSearch::searchSuperModules(bool onlyLinkedModules)
{
  SuperModuleSearch search;
  // A module without links to other modules has no flow in or out, and the search groups
  // the modules by that flow. Recorded teleportation moves flow between modules without
  // links, so there every module is searched.
  const bool leaveOutUnlinked = onlyLinkedModules && !m_config.recordsTeleportation();
  search.superModules.reserve(numTopModules());
  search.superModuleCodelengths.assign(numTopModules(), 0.0);
  if (leaveOutUnlinked) {
    unsigned int numLinkedModules = 0;
    for (const InfoNode& module : m_root)
      numLinkedModules += module.degree() > 0 ? 1 : 0;
    // Nothing to search: every module stays alone
    if (numLinkedModules < 2) {
      for (unsigned int i = 0; i < numTopModules(); ++i)
        search.superModules.push_back(i);
      search.numSuperModules = numTopModules();
      return search;
    }
  }
  const bool shouldMuteNestedMainRun = isMainSearch() && !Log::isThreadMuted();
  // Unmutes again if the search throws InterruptionError.
  Log::ScopedSilentRestore restoreSilent(shouldMuteNestedMainRun);
  if (shouldMuteNestedMainRun)
    Log::setSilent(true);
  const auto superSearch = makeSuperSearch();
  superSearch->initNetwork(m_root, true, leaveOutUnlinked);
  superSearch->run();
  restoreSilent.restore();
  search.codelength = superSearch->getCodelength();
  search.indexCodelength = superSearch->getIndexCodelength();
  search.numSuperModules = superSearch->numTopModules();
  // The modules left out each stay alone, numbered after the super modules found
  auto searchedModule = superSearch->leafNodes().cbegin();
  for (const InfoNode& module : m_root) {
    if (leaveOutUnlinked && module.degree() == 0)
      search.superModules.push_back(search.numSuperModules++);
    else
      search.superModules.push_back((*searchedModule++)->index);
  }
  for (const InfoNode& superModule : superSearch->root())
    search.superModuleCodelengths[superModule.index] = superModule.codelength;
  return search;
}

} // namespace infomap
