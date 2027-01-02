/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "SuperModules.h"
#include "../../core/InfoNode.h"
#include "../PartitionSearch.h"
#include "../../utils/Log.h"
#include "../PartitionTree.h"

#include <algorithm>
#include <numeric>

namespace infomap {

namespace {
  bool isLinked(const InfoNode& module) { return module.degree() > 0; }

  SuperModules eachModuleAlone(const PartitionTree& tree)
  {
    SuperModules alone;
    alone.numSuperModules = tree.numTopModules();
    alone.superModules.resize(tree.numTopModules());
    std::iota(alone.superModules.begin(), alone.superModules.end(), 0U);
    alone.superModuleCodelengths.assign(tree.numTopModules(), 0.0);
    return alone;
  }

  // The modules left out each stay alone, numbered after the super modules found
  SuperModules superModulesOf(const PartitionTree& tree, PartitionSearch& superSearch, bool leftOutUnlinked)
  {
    SuperModules found;
    found.codelength = superSearch.getCodelength();
    found.indexCodelength = superSearch.getIndexCodelength();
    found.numSuperModules = superSearch.tree().numTopModules();
    found.superModules.reserve(tree.numTopModules());
    auto searchedModule = superSearch.tree().leafNodes().cbegin();
    for (const InfoNode& module : tree.root()) {
      if (leftOutUnlinked && !isLinked(module))
        found.superModules.push_back(found.numSuperModules++);
      else
        found.superModules.push_back((*searchedModule++)->index);
    }
    found.superModuleCodelengths.assign(tree.numTopModules(), 0.0);
    for (const InfoNode& superModule : superSearch.tree().root())
      found.superModuleCodelengths[superModule.index] = superModule.codelength();
    return found;
  }
} // namespace

SuperModules searchSuperModules(PartitionSearch& search, bool onlyLinkedModules, unsigned int tuneIterationLimit)
{
  PartitionTree& tree = search.tree();
  // A module without links to other modules has no flow in or out, and the search groups
  // the modules by that flow. Recorded teleportation moves flow between modules without
  // links, so there every module is searched.
  const bool leaveOutUnlinked = onlyLinkedModules && !search.getConfig().recordsTeleportation();
  if (leaveOutUnlinked && std::count_if(tree.root().begin(), tree.root().end(), isLinked) < 2)
    return eachModuleAlone(tree);

  const bool shouldMuteNestedMainRun = search.isMainSearch() && !Log::isThreadMuted();
  // Unmutes again if the search throws InterruptionError.
  Log::ScopedSilentRestore restoreSilent(shouldMuteNestedMainRun);
  if (shouldMuteNestedMainRun)
    Log::setSilent(true);
  const auto superSearch = search.makeSuperSearch(tuneIterationLimit);
  superSearch->initSuperNetwork(tree, leaveOutUnlinked);
  superSearch->run();
  return superModulesOf(tree, *superSearch, leaveOutUnlinked);
}

} // namespace infomap
