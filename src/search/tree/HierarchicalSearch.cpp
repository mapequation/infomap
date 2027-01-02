/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "HierarchicalSearch.h"
#include "ModulePruning.h"
#include "Optimizer.h"
#include "RecursiveSearch.h"
#include "SuperModules.h"
#include "TwoLevelSearch.h"
#include "../../config/Config.h"
#include "../../core/ResultNode.h"
#include "../../network/InitialPartition.h"
#include "../../utils/format.h"
#include "../PartitionSearch.h"
#include "../PreferredLevels.h"
#include "../SearchInvariants.h"
#include "../SearchLog.h"
#include "../TreeFlow.h"
#include "../../core/iterators/InfomapIterator.h"
#include "../../utils/Console.h"
#include "../../utils/Log.h"

#include <algorithm>
#include <cstddef>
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

  LeafPaths pathsOfLeafs(const PartitionTree& tree)
  {
    LeafPaths paths;
    paths.reserve(tree.numLeafNodes());
    for (InfomapLeafIterator it(tree.moduleTree(), 1); !it.isEnd(); ++it)
      paths.add(*it, it.path());
    return paths;
  }

  void keepOnlyTopModules(PartitionTree& tree)
  {
    tree.removeSubModules();
    tree.scoreTree();
  }

  // The leaf module that each node is in, for the nodes of a module of leaf modules in their order
  std::vector<unsigned int> leafModuleOfEachNode(const InfoNode& module)
  {
    std::vector<unsigned int> leafModules;
    unsigned int moduleIndex = 0;
    for (const InfoNode& leafModule : module) {
      leafModules.insert(leafModules.end(), leafModule.childDegree(), moduleIndex);
      ++moduleIndex;
    }
    return leafModules;
  }

  bool areInOneModule(const std::vector<InfoNode*>& nodes)
  {
    return std::all_of(nodes.begin(), nodes.end(), [&](const InfoNode* node) { return node->parent() == nodes[0]->parent(); });
  }

  // Put the nodes of a module in new modules within it. The copies are of those nodes in the same
  // order, each in the module that a search found for it.
  void moveIntoFoundModules(PartitionTree& tree, InfoNode& module, const std::vector<InfoNode*>& copies)
  {
    auto nodes = module.takeChildren();
    std::unordered_map<const InfoNode*, InfoNode*> newModules; // By the module of the search
    for (std::size_t i = 0; i < nodes.size(); ++i) {
      const InfoNode& found = *copies[i]->parent();
      InfoNode*& newModule = newModules[&found];
      if (newModule == nullptr) {
        newModule = &module.addChild(tree.moduleTree().makeModule(found.flowData()));
        newModule->copyObjectiveData(found);
        newModule->index = static_cast<unsigned int>(newModules.size() - 1);
      }
      newModule->addChild(std::move(nodes[i]));
    }
  }

  void fineTuneSubModules(PartitionSearch& search, InfoNode& module)
  {
    const auto leafModules = leafModuleOfEachNode(module);
    module.replaceChildrenWithGrandChildren();

    const auto subSearch = search.makeSubSearch();
    subSearch->initSubNetwork(search.tree(), module);
    subSearch->initPartition(leafModules);
    // Two-level partition and super modules, without the recursion
    subSearch->getConfig().onlySuperModules = true;
    subSearch->run();

    // A single module there is this module, so the nodes are its children already
    const auto& copies = subSearch->tree().leafNodes();
    if (!areInOneModule(copies))
      moveIntoFoundModules(search.tree(), module, copies);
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
      keepOnlyTopModules(tree);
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

  /**
   * Finds super modules of the top modules, and super modules of those, as long as the code gets
   * shorter.
   */
  class SuperLevelSearch {
  public:
    // If the two-level search has looked for the first super modules already, they are known
    SuperLevelSearch(PartitionSearch& search, SuperModules known) : m_search(search), m_tree(search.tree()), m_config(search.getConfig()), m_known(std::move(known)), m_hierarchicalCodelength(search.getCodelength()), m_indexCodelength(search.getIndexCodelength()) {}

    void run()
    {
      if (!m_tree.haveModules())
        throw std::logic_error("Trying to find hierarchical super modules without any modules");
      observeCodebook(m_tree, m_tree.root(), m_indexCodelength, "the search for super modules, the index codebook to beat");

      do {
        const SuperModules found = findSuperModules();
        if (!isWorthLevel(found))
          break;
        logLevel(found);
        addLevel(found);
      } while (m_tree.numNonTrivialTopModules() > 1);

      // The super modules have the flow that enters their modules, from the search for them
      resetFlowOnModules(m_tree);
      logResult();
      m_tree.scoreTree();
      checkInvariants(m_tree, "the super-module search");
      observeTree(m_tree, m_tree.getHierarchicalCodelength(), "the super-module search");
    }

  private:
    SuperModules findSuperModules()
    {
      Console::detail(1, "super iter {}: searching {} modules", m_numLevelsCreated + 1, m_tree.numTopModules());
      if (m_known.superModules.size() != m_tree.numTopModules())
        return searchSuperModules(m_search);
      SuperModules found = std::move(m_known);
      m_known = {};
      return found;
    }

    bool isWorthLevel(const SuperModules& found) const
    {
      if (found.isTrivial()) {
        Console::detail(1, "super: no non-trivial super modules found");
        return false;
      }
      const double bias = m_config.twoLevel
          ? 0.0
          : prefLevelsBias(m_config.preferredNumberOfLevels, m_config.preferredNumberOfLevelsStrength, m_tree.depthOfFirstLeaf() + 1);
      if (!(found.codelength < m_indexCodelength - m_config.minimumCodelengthImprovement + bias)) {
        Console::detail(1, "super: index codebook not improved over one-level");
        return false;
      }
      return true;
    }

    // The super level replaces the index codebook above the modules
    double codelengthWith(const SuperModules& found) const { return m_hierarchicalCodelength + (found.codelength - m_indexCodelength); }

    void addLevel(const SuperModules& found)
    {
      m_hierarchicalCodelength = codelengthWith(found);
      m_search.setActiveNetworkFromChildrenOfRoot();
      m_search.initPartitionFrom(found.superModules);
      m_search.consolidateModules(OldModules::Keep);
      m_tree.updateNumNonTrivialTopModules();
      ++m_numLevelsCreated;

      // Both numbers are index codelengths: the objective now has the codelength of the whole
      // module network, which is another quantity.
      Console::detail(1, "super: consolidated {} modules, index codelength {:g} {} {:g}", m_tree.numTopModules(), m_indexCodelength, Console::arrow(), found.indexCodelength);
      m_indexCodelength = found.indexCodelength;
      observeTree(m_tree, m_hierarchicalCodelength, "adding a level of super modules");
      observeCodebook(m_tree, m_tree.root(), m_indexCodelength, "adding a level of super modules");
    }

    void logLevel(const SuperModules& found)
    {
      const double newCodelength = codelengthWith(found);
      m_progress.addStep(m_hierarchicalCodelength, newCodelength);
      m_progress.update(FMT_STRING("codelength {} · {} top modules"), logText(newCodelength), found.numSuperModules);
      Console::detail(1, "super iter {}: found {} super modules, codelength {:g} + {:g} + {:g} = {:g}", m_numLevelsCreated + 1, found.numSuperModules, found.indexCodelength, found.codelength - found.indexCodelength, newCodelength - found.codelength, newCodelength);
    }

    void logResult()
    {
      m_progress.finish(FMT_STRING("codelength {}, {} top modules"), logText(m_hierarchicalCodelength), m_tree.numTopModules());
      Console::detail(1, "super-level: added {} levels, codelength {}", m_numLevelsCreated, logText(m_hierarchicalCodelength));
    }

    PartitionSearch& m_search;
    PartitionTree& m_tree;
    const Config& m_config;
    SearchProgress m_progress { "Super-level" };
    SuperModules m_known;
    double m_hierarchicalCodelength;
    double m_indexCodelength;
    unsigned int m_numLevelsCreated = 0;
  };

  void searchWithinModules(PartitionSearch& search)
  {
    // The recursion searches a copy of one module at a time, and the largest can hold nearly
    // the whole network. The buffers of the search before it are not used beside it.
    search.optimizer().releaseSearchBuffers();
    recursivePartition(search);
    dissolveUnprofitableModules(search.tree());
  }

  // Search within the super modules from the start, without the modules that they were made of.
  // That can end with a longer code than the tree with those, so keep it to fall back on.
  void searchWithinTopModules(PartitionSearch& search)
  {
    PartitionTree& tree = search.tree();
    const LeafPaths superLevelTree = pathsOfLeafs(tree);
    const double superLevelCodelength = tree.getHierarchicalCodelength();

    keepOnlyTopModules(tree);
    searchWithinModules(search);

    if (tree.getHierarchicalCodelength() > superLevelCodelength + search.getConfig().minimumCodelengthImprovement) {
      Console::detail(1, "recursive: codelength {} above the super-level tree's {}, restoring it", logText(tree.getHierarchicalCodelength()), logText(superLevelCodelength));
      search.initTree(superLevelTree.toNodePaths());
    }
  }

  void findTree(PartitionSearch& search)
  {
    const Config& config = search.getConfig();
    PartitionTree& tree = search.tree();

    TwoLevelSearch twoLevelSearch(search);
    twoLevelSearch.run();
    if (tree.numTopModules() == 1 || tree.numTopModules() == tree.numLeafNodes()) {
      Console::detail(1, "trivial partition, skipping hierarchical search");
      return;
    }
    if (tree.numTopModules() > tree.preferredNumberOfModules())
      SuperLevelSearch(search, twoLevelSearch.takeSuperModules()).run();

    if (config.onlySuperModules) {
      keepOnlyTopModules(tree);
      observeTree(tree, tree.getHierarchicalCodelength(), "keeping only the super modules");
    } else if (config.fastHierarchicalSolution == 0) {
      searchWithinTopModules(search);
    } else if (config.fastHierarchicalSolution == 1) {
      searchWithinModules(search);
    }
  }
} // namespace

void hierarchicalPartition(PartitionSearch& search)
{
  Console::detail(1, "hierarchical partition");
  if (search.tree().maxTreeDepth() > 2)
    refineTree(search);
  else
    findTree(search);
}

} // namespace infomap
