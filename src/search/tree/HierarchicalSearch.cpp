/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "HierarchicalSearch.h"
#include "ModulePruning.h"
#include "RecursiveSearch.h"
#include "SuperModules.h"
#include "TwoLevelSearch.h"
#include "../PartitionSearch.h"
#include "../PreferredLevels.h"
#include "../SearchInvariants.h"
#include "../SearchLog.h"
#include "../TreeFlow.h"
#include "../../core/iterators/InfomapIterator.h"
#include "../../utils/Console.h"
#include "../../utils/Log.h"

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

    void add(const ResultNode& leaf, const Path& path)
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
          paths.push_back({ m_nodeIds[leaf], path });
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
    std::vector<unsigned int> modules;
    unsigned int moduleIndex = 0;
    for (InfoNode& leafModule : module) {
      modules.insert(modules.end(), leafModule.childDegree(), moduleIndex);
      ++moduleIndex;
    }
    module.replaceChildrenWithGrandChildren();

    const auto subSearch = search.makeSubSearch();
    subSearch->initSubNetwork(search.tree(), module);
    subSearch->initPartition(modules);
    // Two-level partition and super modules, without the recursion
    subSearch->getConfig().onlySuperModules = true;
    subSearch->run();

    // The leaf nodes of the search are copies of those of the module, in the same order. A single
    // module there is this module, so the leaf nodes are its children already.
    const auto& copies = subSearch->tree().leafNodes();
    const bool oneModule = std::all_of(copies.begin(), copies.end(), [&](const InfoNode* copy) { return copy->parent() == copies[0]->parent(); });
    if (!oneModule) {
      auto leafs = module.takeChildren();
      std::unordered_map<const InfoNode*, InfoNode*> newModules; // By the module of the search
      for (std::size_t i = 0; i < leafs.size(); ++i) {
        const InfoNode& found = *copies[i]->parent();
        InfoNode*& newModule = newModules[&found];
        if (newModule == nullptr) {
          newModule = &module.addChild(search.tree().moduleTree().makeModule(found.flowData()));
          newModule->copyObjectiveData(found);
          newModule->index = static_cast<unsigned int>(newModules.size() - 1);
        }
        newModule->addChild(std::move(leafs[i]));
      }
    }
    module.setCodelength(search.tree().calcCodelength(module));
  }

  void fineTuneBottomModules(PartitionSearch& search)
  {
    // Every child counts, since the branches of the tree can differ in depth
    const auto isModuleOfLeafModules = [](const InfoNode& module) {
      return std::all_of(module.begin(), module.end(), [](const InfoNode& child) { return child.isLeafModule(); });
    };

    double codelengthBefore = 0.0;
    double codelengthAfter = 0.0;
    {
      Log::ScopedSilentRestore restoreSilent(search.isMainSearch() && !Log::isThreadMuted());
      for (InfoNode& module : search.tree().root().modules()) {
        if (!isModuleOfLeafModules(module))
          continue;
        codelengthBefore += module.codelength();
        fineTuneSubModules(search, module);
        codelengthAfter += module.codelength();
      }
    }
    Console::detail(1, "fine-tune bottom modules: improvement {:g}% {} codelength {}", (codelengthBefore < 1e-16 ? 0.0 : (codelengthBefore - codelengthAfter) / codelengthBefore * 100), Console::arrow(), logText(codelengthAfter));
  }

  void refineTree(PartitionSearch& search)
  {
    const Config& config = search.getConfig();
    PartitionTree& tree = search.tree();
    Console::detail(1, "continuing from a tree with {} levels", tree.maxTreeDepth());
    // There was no coarse-tuning of this tree
    search.subModules() = {};

    if (config.fastHierarchicalSolution == 0) {
      Console::detail(1, "removing sub modules");
      tree.removeSubModules();
      tree.scoreTree();
    } else if (config.fastHierarchicalSolution == 1) {
      fineTuneBottomModules(search);
      tree.scoreTree();
    }

    recursivePartition(search);
    dissolveUnprofitableModules(tree);
    // -F keeps the upper levels of the tree, which no search has compared with a module without
    // them. Dissolving first can do better, as it lifts one level at a time, and it is done again
    // for the levels that a flattened module no longer pays for.
    if (config.fastHierarchicalSolution == 1 && flattenUnprofitableModules(tree) > 0)
      dissolveUnprofitableModules(tree);
  }

  // Find super modules of the top modules, and super modules of those, as long as the code gets
  // shorter. If the two-level search has looked for the first already, they are known.
  void addSuperLevels(PartitionSearch& search, SuperModules known)
  {
    const Config& config = search.getConfig();
    PartitionTree& tree = search.tree();
    if (!tree.haveModules())
      throw std::logic_error("Trying to find hierarchical super modules without any modules");

    SearchProgress progress("Super-level");
    const unsigned int initialDepth = tree.depthOfFirstLeaf();
    double hierarchicalCodelength = search.getCodelength();
    double indexCodelength = search.getIndexCodelength();
    observeCodebook(tree, tree.root(), indexCodelength, "the search for super modules, the index codebook to beat");
    unsigned int numLevelsCreated = 0;

    // Add index codebooks as long as the code gets shorter
    do {
      Console::detail(1, "super iter {}: searching {} modules", numLevelsCreated + 1, tree.numTopModules());
      const SuperModules found = known.superModules.size() == tree.numTopModules() ? std::move(known) : searchSuperModules(search);
      known = {};
      if (found.numSuperModules == 1 || found.numSuperModules == tree.numTopModules()) {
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
      search.consolidateModules(OldModules::Keep);
      tree.updateNumNonTrivialTopModules();
      ++numLevelsCreated;

      // Both numbers are index codelengths: the objective now has the codelength of the whole
      // module network, which is another quantity.
      Console::detail(1, "super: consolidated {} modules, index codelength {:g} {} {:g}", tree.numTopModules(), indexCodelength, Console::arrow(), found.indexCodelength);
      indexCodelength = found.indexCodelength;
      observeTree(tree, hierarchicalCodelength, "adding a level of super modules");
      observeCodebook(tree, tree.root(), indexCodelength, "adding a level of super modules");
    } while (tree.numNonTrivialTopModules() > 1);

    // The super modules have the flow that enters their modules, from the search for them
    resetFlowOnModules(tree);

    progress.finish(FMT_STRING("codelength {}, {} top modules"), logText(hierarchicalCodelength), tree.numTopModules());
    Console::detail(1, "super-level: added {} levels, codelength {}", numLevelsCreated, logText(hierarchicalCodelength));
    tree.scoreTree();
    checkInvariants(tree, "the super-module search");
    observeTree(tree, tree.getHierarchicalCodelength(), "the super-module search");
  }
} // namespace

void hierarchicalPartition(PartitionSearch& search)
{
  const Config& config = search.getConfig();
  PartitionTree& tree = search.tree();
  Console::detail(1, "hierarchical partition");
  if (tree.maxTreeDepth() > 2) {
    refineTree(search);
    return;
  }

  TwoLevelSearch twoLevelSearch(search);
  twoLevelSearch.run();
  if (tree.numTopModules() == 1 || tree.numTopModules() == tree.numLeafNodes()) {
    Console::detail(1, "trivial partition, skipping hierarchical search");
    return;
  }
  if (tree.numTopModules() > tree.preferredNumberOfModules())
    addSuperLevels(search, twoLevelSearch.takeSuperModules());
  if (config.onlySuperModules) {
    tree.removeSubModules();
    tree.scoreTree();
    observeTree(tree, tree.getHierarchicalCodelength(), "keeping only the super modules");
    return;
  }
  if (config.fastHierarchicalSolution >= 2)
    return;

  // The recursive search starts over from the super modules, and can end with a longer code than
  // the tree of super levels that it throws away. Keep that tree to fall back on.
  LeafPaths superLevelTree;
  const double superLevelCodelength = tree.getHierarchicalCodelength();
  if (config.fastHierarchicalSolution == 0) {
    superLevelTree.reserve(tree.numLeafNodes());
    for (InfomapLeafIterator it(tree.moduleTree(), 1); !it.isEnd(); ++it)
      superLevelTree.add(*it, it.path());
    tree.removeSubModules();
    tree.scoreTree();
  }

  // The recursion searches a copy of one module at a time, and the largest can hold nearly
  // the whole network. The buffers of the search above are not used beside it.
  search.optimizer().releaseSearchBuffers();
  recursivePartition(search);
  dissolveUnprofitableModules(tree);

  if (!superLevelTree.empty() && tree.getHierarchicalCodelength() > superLevelCodelength + config.minimumCodelengthImprovement) {
    Console::detail(1, "recursive: codelength {} above the super-level tree's {}, restoring it", logText(tree.getHierarchicalCodelength()), logText(superLevelCodelength));
    search.initTree(superLevelTree.toNodePaths());
  }
}

} // namespace infomap
