/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "HierarchicalSearch.h"
#include "ModulePruning.h"
#include "PartitionSearch.h"
#include "RecursiveSearch.h"
#include "SearchInvariants.h"
#include "SearchLog.h"
#include "SubPartition.h"
#include "SuperModules.h"
#include "TreeFlow.h"
#include "TwoLevelSearch.h"
#include "../core/iterators/InfomapIterator.h"
#include "../utils/Console.h"
#include "../utils/Log.h"

#include <algorithm>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infomap {

namespace {
  // The path to each leaf node in the order of the tree. The leaves of a module follow each
  // other and differ only in the last step, so the path is kept once per module.
  class LeafPaths {
  public:
    bool empty() const noexcept { return m_nodeIds.empty(); }

    void reserve(unsigned int numLeafs) { m_nodeIds.reserve(numLeafs); }

    void add(const InfoNode& leaf, const Path& path)
    {
      if (m_modules.empty() || m_lastParent != leaf.parent())
        m_modules.push_back({ path, static_cast<unsigned int>(m_nodeIds.size()) });
      m_lastParent = leaf.parent();
      m_nodeIds.push_back(leaf.stateId);
    }

    NodePaths toNodePaths() const
    {
      NodePaths paths;
      paths.reserve(m_nodeIds.size());
      for (std::size_t i = 0; i < m_modules.size(); ++i) {
        Path path = m_modules[i].pathToFirstLeaf;
        const auto end = i + 1 < m_modules.size() ? m_modules[i + 1].firstLeaf : m_nodeIds.size();
        for (std::size_t leaf = m_modules[i].firstLeaf; leaf < end; ++leaf) {
          paths.emplace_back(m_nodeIds[leaf], path);
          ++path.back();
        }
      }
      return paths;
    }

  private:
    struct Module {
      Path pathToFirstLeaf;
      unsigned int firstLeaf;
    };
    std::vector<unsigned int> m_nodeIds;
    std::vector<Module> m_modules;
    const InfoNode* m_lastParent = nullptr;
  };

  void fineTuneSubModules(PartitionSearch& search, InfoNode& module)
  {
    std::vector<InfoNode*> leafs;
    std::vector<unsigned int> modules;
    unsigned int moduleIndex = 0;
    for (InfoNode& leafModule : module) {
      for (InfoNode& leaf : leafModule) {
        leafs.push_back(&leaf);
        modules.push_back(moduleIndex);
      }
      ++moduleIndex;
    }
    module.replaceChildrenWithGrandChildren();

    const auto subSearch = search.makeSubSearch();
    subSearch->initNetwork(module);
    subSearch->initPartition(modules);
    // Two-level partition and super modules, without the recursion
    subSearch->getConfig().onlySuperModules = true;
    subSearch->run();

    // The leaf nodes of the search are copies of those of the module, in the same order. A single
    // module there is this module, so the leaf nodes are its children already.
    const auto& copies = subSearch->leafNodes();
    const bool oneModule = std::all_of(copies.begin(), copies.end(), [&](const InfoNode* copy) { return copy->parent() == copies[0]->parent(); });
    if (!oneModule) {
      module.releaseChildren();
      std::unordered_map<const InfoNode*, InfoNode*> newModules; // By the module of the search
      for (std::size_t i = 0; i < leafs.size(); ++i) {
        const InfoNode& found = *copies[i]->parent();
        InfoNode*& newModule = newModules[&found];
        if (newModule == nullptr) {
          newModule = &search.allocNode(found.data);
          copyModuleAggregates(*newModule, found);
          newModule->index = static_cast<unsigned int>(newModules.size() - 1);
          module.addChild(newModule);
        }
        newModule->addChild(leafs[i]);
      }
    }
    module.codelength = search.calcCodelength(module);
  }

  void fineTuneBottomModules(PartitionSearch& search)
  {
    // Every child counts, since the branches of the tree can differ in depth
    const auto isModuleOfLeafModules = [](const InfoNode& module) {
      return !module.isLeaf() && std::all_of(module.begin_child(), module.end_child(), [](const InfoNode& child) { return child.isLeafModule(); });
    };

    double codelengthBefore = 0.0;
    double codelengthAfter = 0.0;
    {
      Log::ScopedSilentRestore restoreSilent(search.isMainSearch() && !Log::isThreadMuted());
      for (InfoNode& module : search.root().infomapTree()) {
        if (!isModuleOfLeafModules(module))
          continue;
        codelengthBefore += module.codelength;
        fineTuneSubModules(search, module);
        codelengthAfter += module.codelength;
      }
    }
    Console::detail(1, "fine-tune bottom modules: improvement {:g}% {} codelength {}", (codelengthBefore < 1e-16 ? 0.0 : (codelengthBefore - codelengthAfter) / codelengthBefore * 100), Console::arrow(), logText(codelengthAfter));
  }

  void refineTree(PartitionSearch& search)
  {
    const Config& config = search.getConfig();
    Console::detail(1, "continuing from a tree with {} levels", search.maxTreeDepth());
    // There was no coarse-tuning, so no leaf node has a sub-module
    for (InfoNode* leafNode : search.leafNodes())
      leafNode->subModule = InfoNode::noSubModule;

    if (config.fastHierarchicalSolution == 0) {
      Console::detail(1, "removing sub modules");
      search.removeSubModules(true);
      search.scoreTree();
    } else if (config.fastHierarchicalSolution == 1) {
      fineTuneBottomModules(search);
      search.scoreTree();
    }

    recursivePartition(search);
    dissolveUnprofitableModules(search);
    // -F keeps the upper levels of the tree, which no search has compared with a module without
    // them. Dissolving first can do better, as it lifts one level at a time, and it is done again
    // for the levels that a flattened module no longer pays for.
    if (config.fastHierarchicalSolution == 1 && flattenUnprofitableModules(search) > 0)
      dissolveUnprofitableModules(search);
  }

  // Find super modules of the top modules, and super modules of those, as long as the code gets
  // shorter. If the two-level search has looked for the first already, they are known.
  void addSuperLevels(PartitionSearch& search, SuperModules known)
  {
    const Config& config = search.getConfig();
    if (!search.haveModules())
      throw std::logic_error("Trying to find hierarchical super modules without any modules");

    SearchProgress progress("Super-level");
    const unsigned int initialDepth = search.depthOfFirstLeaf();
    double hierarchicalCodelength = search.getCodelength();
    double indexCodelength = search.getIndexCodelength();
    unsigned int numLevelsCreated = 0;

    // Add index codebooks as long as the code gets shorter
    do {
      Console::detail(1, "super iter {}: searching {} modules", numLevelsCreated + 1, search.numTopModules());
      const SuperModules found = known.superModules.size() == search.numTopModules() ? std::move(known) : searchSuperModules(search);
      known = {};
      if (found.numSuperModules == 1 || found.numSuperModules == search.numTopModules()) {
        Console::detail(1, "super: no non-trivial super modules found");
        break;
      }

      const double bias = config.twoLevel
          ? 0.0
          : prefLevelsBias(config.preferredNumberOfLevels, config.preferredNumberOfLevelsStrength, initialDepth + numLevelsCreated + 1);
      if (!(found.codelength < indexCodelength - config.minimumCodelengthImprovement + bias)) {
        Console::detail(1, "super: index codebook not improved over one-level");
        break;
      }

      // The super level replaces the index codebook above the modules
      const double newCodelength = hierarchicalCodelength + (found.codelength - indexCodelength);
      progress.addStep(hierarchicalCodelength, newCodelength);
      progress.update(FMT_STRING("codelength {} · {} top modules"), logText(newCodelength), found.numSuperModules);
      Console::detail(1, "super iter {}: found {} super modules, codelength {:g} + {:g} + {:g} = {:g}", numLevelsCreated + 1, found.numSuperModules, found.indexCodelength, found.codelength - found.indexCodelength, newCodelength - found.codelength, newCodelength);
      hierarchicalCodelength = newCodelength;

      search.setActiveNetworkFromChildrenOfRoot();
      search.initPartitionFrom(found.superModules);
      search.consolidateModules(false);
      search.updateNumNonTrivialTopModules();
      ++numLevelsCreated;

      // Both numbers are index codelengths: the objective now has the codelength of the whole
      // module network, which is another quantity.
      Console::detail(1, "super: consolidated {} modules, index codelength {:g} {} {:g}", search.numTopModules(), indexCodelength, Console::arrow(), found.indexCodelength);
      indexCodelength = found.indexCodelength;
    } while (search.numNonTrivialTopModules() > 1);

    // The super modules have the flow that enters their modules, from the search for them
    resetFlowOnModules(search);

    progress.finish(FMT_STRING("codelength {}, {} top modules"), logText(hierarchicalCodelength), search.numTopModules());
    Console::detail(1, "super-level: added {} levels, codelength {}", numLevelsCreated, logText(hierarchicalCodelength));
    search.scoreTree();
    checkInvariants(search, "the super-module search");
  }
} // namespace

void hierarchicalPartition(PartitionSearch& search)
{
  const Config& config = search.getConfig();
  Console::detail(1, "hierarchical partition");
  if (search.maxTreeDepth() > 2) {
    refineTree(search);
    return;
  }

  TwoLevelSearch twoLevelSearch(search);
  twoLevelSearch.run();
  if (search.numTopModules() == 1 || search.numTopModules() == search.numLeafNodes()) {
    Console::detail(1, "trivial partition, skipping hierarchical search");
    return;
  }
  if (search.numTopModules() > config.preferredNumberOfModules)
    addSuperLevels(search, twoLevelSearch.takeSuperModules());
  if (config.onlySuperModules) {
    search.removeSubModules(true);
    search.scoreTree();
    return;
  }
  if (config.fastHierarchicalSolution >= 2)
    return;

  // The recursive search starts over from the super modules, and can end with a longer code than
  // the tree of super levels that it throws away. Keep that tree to fall back on.
  LeafPaths superLevelTree;
  const double superLevelCodelength = search.getHierarchicalCodelength();
  if (config.fastHierarchicalSolution == 0) {
    superLevelTree.reserve(search.numLeafNodes());
    for (InfomapLeafIterator it(&search.root(), 1); !it.isEnd(); ++it)
      superLevelTree.add(*it, it.path());
    search.removeSubModules(true);
    search.scoreTree();
  }

  // The recursion searches a copy of one module at a time, and the largest can hold nearly
  // the whole network. The buffers of the search above are not used beside it.
  search.optimizer().releaseSearchBuffers();
  recursivePartition(search);
  dissolveUnprofitableModules(search);

  if (!superLevelTree.empty() && search.getHierarchicalCodelength() > superLevelCodelength + config.minimumCodelengthImprovement) {
    Console::detail(1, "recursive: codelength {} above the super-level tree's {}, restoring it", logText(search.getHierarchicalCodelength()), logText(superLevelCodelength));
    search.initTree(superLevelTree.toNodePaths());
  }
}

} // namespace infomap
