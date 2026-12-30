/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "SubModuleSearch.h"
#include "../PartitionSearch.h"
#include "../../core/InfoNode.h"
#include "../../utils/InfomapError.h"
#include "../../utils/Log.h"
#include "../../utils/ThreadConfig.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <exception>
#include <utility>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

namespace {
  // Bit by bit, as a difference in the last one can lead a search another way
  template <typename Flow>
  bool areIdentical(const Flow& a, const Flow& b) noexcept { return std::memcmp(&a, &b, sizeof(Flow)) == 0; }

  // The index of each child of the modules, module by module. The children of a module are
  // a linked list through memory, so the processor waits for one before it can ask for the
  // next. Following the lists of several modules in turn has it wait for them together.
  void listChildIndices(const std::vector<ModuleNode*>& modules, std::vector<unsigned int>& indices)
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
        const ModuleNode& module = **nextModule++;
        lane = { module.firstChild(), nextPlace };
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
        lane.node = lane.node->next();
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
} // namespace

SubModuleSearch::SubModuleSearch(PartitionSearch& search) : m_search(search), m_tree(search.tree()) {}

void SubModuleSearch::searchTopModules()
{
  std::vector<ModuleNode*> modules;
  modules.reserve(m_tree.numTopModules());
  for (ModuleNode& module : m_tree.root().childModules())
    modules.push_back(&module);

  Found searched = listModules(modules);

  // Tuning leaves many modules as they were, and those have the same sub-modules as last time.
  // Search the others with the largest first, so that the threads end at about the same time.
  auto toSearch = reuseSubModules(modules, searched);
  std::sort(toSearch.begin(), toSearch.end(), [&searched](unsigned int a, unsigned int b) {
    const auto sizeA = searched.modules[a].size;
    const auto sizeB = searched.modules[b].size;
    return sizeA > sizeB || (sizeA == sizeB && a < b);
  });

  searchInParallel(modules, toSearch, searched);
  m_found = std::move(searched);
}

SubModuleSearch::Found SubModuleSearch::listModules(const std::vector<ModuleNode*>& modules) const
{
  Found searched;
  searched.modules.reserve(modules.size());
  unsigned int numLeaves = 0;
  for (const ModuleNode* module : modules) {
    searched.modules.push_back({ numLeaves, module->childDegree(), 1, module->flowData() });
    numLeaves += module->childDegree();
  }
  for (unsigned int i = 0; i < m_tree.numLeafNodes(); ++i)
    m_tree.leafNodes()[i]->index = i;
  searched.leaves.resize(numLeaves);
  listChildIndices(modules, searched.leaves);
  searched.subModules.assign(numLeaves, 0);
  return searched;
}

void SubModuleSearch::searchInParallel(const std::vector<ModuleNode*>& modules, const std::vector<unsigned int>& toSearch, Found& searched) const
{
  // A search takes its random numbers from the seed of the run, so what it finds does not depend
  // on the order. No exception may leave the parallel region: the first is thrown after it.
  std::vector<std::exception_ptr> errors(modules.size());
  if (hasIdleThreads()) {
    spawnSearches(modules, toSearch, searched, errors);
  } else {
    const int numSearches = static_cast<int>(toSearch.size());
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 1) if (m_search.isMainSearch() && m_search.isWorthThreads() && !omp_in_parallel())
#endif
    for (int i = 0; i < numSearches; ++i) {
      const auto moduleIndex = toSearch[static_cast<std::size_t>(i)];
      Log::ScopedMute muteWorker(m_search.isMainSearch());
      searchModule(*modules[moduleIndex], searched.modules[moduleIndex], searched, errors[moduleIndex]);
    }
  }
  m_search.throwIfInterrupted();
  for (const auto& error : errors) {
    if (error)
      std::rethrow_exception(error);
  }
}

// The recursive search has a task for each module, and with parallel trials each trial has a
// thread. If one module holds much of the network, or the last trials are fewer than the threads,
// the other threads run out of work long before that is done.
bool SubModuleSearch::hasIdleThreads() const
{
#ifdef _OPENMP
  constexpr unsigned int minNodes = 1000;
  return m_tree.numLeafNodes() >= minNodes && omp_get_num_threads() > 1 && mayMakeTasks();
#else
  return false;
#endif
}

// Does nothing but spawn, as test/tsan.supp hides what ThreadSanitizer reports in here
void SubModuleSearch::spawnSearches(const std::vector<ModuleNode*>& modules, const std::vector<unsigned int>& toSearch, Found& searched, std::vector<std::exception_ptr>& errors) const
{
  for (const unsigned int moduleIndex : toSearch) {
    ModuleNode* module = modules[moduleIndex];
    Module* found = &searched.modules[moduleIndex];
    std::exception_ptr* error = &errors[moduleIndex];
#ifdef _OPENMP
#pragma omp task firstprivate(module, found, error) shared(searched)
#endif
    {
      Log::ScopedMute muteTask;
      searchModule(*module, *found, searched, *error);
    }
  }
#ifdef _OPENMP
#pragma omp taskwait
#endif
}

void SubModuleSearch::searchModule(ModuleNode& module, Module& found, Found& searched, std::exception_ptr& error) const noexcept
{
  try {
    if (m_search.isInterruptRequested())
      return;
#ifdef _OPENMP
    m_search.recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#endif
    prefetchLeafNodes(&searched.leaves[found.start], found.size);
    found.numSubModules = findSubModules(module, &searched.subModules[found.start]);
  } catch (...) {
    error = std::current_exception();
  }
}

// A search within a module starts by reading its nodes one after the other along the list of
// siblings, each from another place in memory. Ask for them all at once instead.
void SubModuleSearch::prefetchLeafNodes(const unsigned int* leaves, unsigned int numLeaves) const
{
  // The first ones asked for would be gone from the cache when they are read
  constexpr unsigned int maxNodesToPrefetch = 4096;
  if (numLeaves > maxNodesToPrefetch)
    return;
  for (unsigned int k = 0; k < numLeaves; ++k)
    m_tree.leafNodes()[leaves[k]]->prefetchAll();
  for (unsigned int k = 0; k < numLeaves; ++k)
    m_tree.leafNodes()[leaves[k]]->prefetchEdges();
}

std::vector<unsigned int> SubModuleSearch::Found::subModuleOfEachLeaf() const
{
  std::vector<unsigned int> subModuleOfLeaf(leaves.size());
  unsigned int firstSubModule = 0;
  for (const auto& module : modules) {
    for (unsigned int k = module.start; k < module.start + module.size; ++k)
      subModuleOfLeaf[leaves[k]] = subModules[k] + firstSubModule;
    firstSubModule += module.numSubModules;
  }
  return subModuleOfLeaf;
}

std::vector<unsigned int> SubModuleSearch::reuseSubModules(const std::vector<ModuleNode*>& modules, Found& searched)
{
  const auto last = std::move(m_found);
  m_found = {};
  std::vector<const Module*> lastModuleOfLeaf(last.leaves.size(), nullptr);
  for (const auto& module : last.modules) {
    for (unsigned int k = module.start; k < module.start + module.size; ++k)
      lastModuleOfLeaf[last.leaves[k]] = &module;
  }

  const auto findLast = [&](const Module& module) -> const Module* {
    // With an engine of the host, a search from the same start can draw other numbers
    if (last.modules.empty() || m_search.random().hasCustomEngine())
      return nullptr;
    const auto leaves = searched.leaves.cbegin() + module.start;
    const auto* lastModule = lastModuleOfLeaf[*leaves];
    // A search depends on the leaf nodes, their order and the flow of the module, which is a
    // running sum: another way to the same leaf nodes can have rounded it differently
    if (lastModule->size != module.size || !areIdentical<NodeFlow>(lastModule->data, module.data) || !areIdentical<TeleportFlow>(lastModule->data, module.data)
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

unsigned int SubModuleSearch::findSubModules(ModuleNode& module, unsigned int* subModules) const
{
  const auto search = m_search.makeCoarseTuneSearch(module);
  search->initNetwork(module);
  search->run();

  for (const auto* leaf : search->tree().leafNodes())
    *subModules++ = leaf->index;
  return search->tree().numTopModules();
}

void SubModuleSearch::storeInLeafNodes() const
{
  m_tree.moduleTree().setSubModules(m_found.subModuleOfEachLeaf());
}

} // namespace infomap
