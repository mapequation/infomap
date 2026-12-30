/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "SuperModules.h"
#include "../PartitionSearch.h"
#include "../../utils/Log.h"

#include <algorithm>
#include <numeric>

namespace infomap {

SuperModules searchSuperModules(PartitionSearch& search, bool onlyLinkedModules, unsigned int tuneIterationLimit)
{
  SuperModules found;
  PartitionTree& tree = search.tree();
  // A module without links to other modules has no flow in or out, and the search groups
  // the modules by that flow. Recorded teleportation moves flow between modules without
  // links, so there every module is searched.
  const bool leaveOutUnlinked = onlyLinkedModules && !search.getConfig().recordsTeleportation();
  found.superModules.reserve(tree.numTopModules());
  found.superModuleCodelengths.assign(tree.numTopModules(), 0.0);
  if (leaveOutUnlinked) {
    const auto numLinkedModules = std::count_if(tree.root().begin(), tree.root().end(), [](const InfoNode& module) { return module.degree() > 0; });
    // Nothing to search: every module stays alone
    if (numLinkedModules < 2) {
      found.superModules.resize(tree.numTopModules());
      std::iota(found.superModules.begin(), found.superModules.end(), 0U);
      found.numSuperModules = tree.numTopModules();
      return found;
    }
  }
  const bool shouldMuteNestedMainRun = search.isMainSearch() && !Log::isThreadMuted();
  // Unmutes again if the search throws InterruptionError.
  Log::ScopedSilentRestore restoreSilent(shouldMuteNestedMainRun);
  if (shouldMuteNestedMainRun)
    Log::setSilent(true);
  const auto superSearch = search.makeSuperSearch(tuneIterationLimit);
  superSearch->initNetwork(tree.root(), true, leaveOutUnlinked);
  superSearch->run();
  restoreSilent.restore();
  found.codelength = superSearch->getCodelength();
  found.indexCodelength = superSearch->getIndexCodelength();
  found.numSuperModules = superSearch->tree().numTopModules();
  // The modules left out each stay alone, numbered after the super modules found
  auto searchedModule = superSearch->tree().leafNodes().cbegin();
  for (const ModuleNode& module : tree.root().childModules()) {
    if (leaveOutUnlinked && module.degree() == 0)
      found.superModules.push_back(found.numSuperModules++);
    else
      found.superModules.push_back((*searchedModule++)->index);
  }
  for (const ModuleNode& superModule : superSearch->tree().root().childModules())
    found.superModuleCodelengths[superModule.index] = superModule.codelength;
  return found;
}

} // namespace infomap
