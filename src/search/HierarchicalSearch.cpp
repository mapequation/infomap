/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionSearch.h"
#include "SearchLog.h"
#include "SubPartition.h"
#include "../core/iterators/InfomapIterator.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/format.h"

#include <algorithm>
#include <stdexcept>
#include <string>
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
      if (m_modules.empty() || m_lastParent != leaf.parent)
        m_modules.push_back({ path, static_cast<unsigned int>(m_nodeIds.size()) });
      m_lastParent = leaf.parent;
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
} // namespace

void PartitionSearch::hierarchicalPartition()
{
  Console::detail(1, "hierarchical partition");

  const auto depth = maxTreeDepth();
  if (depth > 2) {
    Console::detail(1, "continuing from a tree with {} levels", depth);
    // There was no coarse-tuning, so no leaf node has a sub-module
    m_searchedModules = {};
    storeSubModules();

    if (m_config.fastHierarchicalSolution == 0) {
      Console::detail(1, "removing sub modules");
      removeSubModules(true);
      scoreTree();
    }

    else if (m_config.fastHierarchicalSolution == 1) {
      Log::ScopedSilentRestore restoreSilent(isMainSearch() && !Log::isThreadMuted());

      double codelengthBefore = 0.0;
      double codelengthAfter = 0.0;

      // Fine-tune only modules whose children are all leaf modules. Testing the first
      // child is not enough on a ragged tree: a module with a leaf module first and a
      // deeper module or a lone leaf next would size its buffers by the wrong leaf
      // count and write past them.
      const auto isModuleOfLeafModules = [](const InfoNode& module) {
        if (module.isLeaf())
          return false;
        for (const InfoNode& child : module) {
          if (!child.isLeafModule())
            return false;
        }
        return true;
      };

      for (InfoNode& module : m_root.infomapTree()) {
        if (isModuleOfLeafModules(module)) {
          codelengthBefore += module.codelength;
          unsigned int numLeafs = 0;
          for (auto& leafModule : module) {
            numLeafs += leafModule.childDegree();
          }

          std::vector<unsigned int> modules(numLeafs);
          std::vector<InfoNode*> leafs(numLeafs);

          unsigned int i = 0;
          for (auto it = module.begin_tree(); !it.isEnd(); ++it) {
            if (it->isLeaf()) {
              modules[i] = it.moduleIndex();
              leafs[i] = it.current();
              ++i;
            }
          }

          module.replaceChildrenWithGrandChildren();

          const auto subSearch = makeSubSearch();
          subSearch->initNetwork(module);
          subSearch->initPartition(modules);
          // Two-level partition and super modules, without the recursion
          subSearch->getConfig().onlySuperModules = true;
          subSearch->run();

          // Group the leaves by their module in the sub-search. The leaf's index is not
          // that module: it can keep the id of an earlier aggregation level, so leaves in
          // one module carried different ids, and each id got a copy of the whole module's
          // flow.
          std::vector<const InfoNode*> subLeafModules(numLeafs);
          i = 0;
          for (auto& subLeafPtr : subSearch->leafNodes()) {
            subLeafModules[i] = subLeafPtr->parent;
            ++i;
          }

          // Create new sub modules
          module.releaseChildren();

          // One sub module is the module itself: wrapping the leaves in it left a module
          // with a single child, a codebook with one codeword that the recursion below
          // never questions, and that the dissolve pass cannot remove under
          // --preferred-number-of-modules. Keep the leaves as the module's children.
          const bool oneSubModule = std::all_of(subLeafModules.begin(), subLeafModules.end(), [&](const InfoNode* subModule) { return subModule == subLeafModules[0]; });
          if (oneSubModule) {
            for (InfoNode* leaf : leafs)
              module.addChild(leaf);
          }

          std::unordered_map<const InfoNode*, InfoNode*> subModules;
          for (unsigned int j = 0; j < numLeafs && !oneSubModule; ++j) {
            InfoNode* leaf = leafs[j];
            const InfoNode& subModule = *subLeafModules[j];
            auto inserted = subModules.emplace(&subModule, nullptr);
            if (inserted.second) {
              InfoNode& newModule = allocNode(subModule.data);
              copyModuleAggregates(newModule, subModule);
              newModule.index = static_cast<unsigned int>(subModules.size() - 1);
              module.addChild(&newModule);
              inserted.first->second = &newModule;
            }
            inserted.first->second->addChild(leaf);
          }
          module.codelength = calcCodelength(module);
          codelengthAfter += module.codelength;
        }
      }

      restoreSilent.restore();

      const double diffCodelength = codelengthBefore - codelengthAfter;
      Console::detail(1, "fine-tune bottom modules: improvement {:g}% {} codelength {}", (codelengthBefore < 1e-16 ? 0.0 : diffCodelength / codelengthBefore * 100), Console::arrow(), logText(codelengthAfter));

      // The recursion below starts from m_hierarchicalCodelength and the leaf modules'
      // codelength terms. Both still describe the seed tree, and the new sub modules have
      // no term at all, so re-score the fine-tuned tree.
      scoreTree();
    }

    recursivePartition();
    dissolveUnprofitableModules();
    // -F keeps the seed's upper levels, and only modules of leaf modules were fine-tuned
    // above, so a seeded sub-tree may code worse than its module flat. After the
    // dissolve pass, which can do better by lifting one level than by removing them all,
    // and once more after it, for the levels a flattened module no longer pays for.
    if (m_config.fastHierarchicalSolution == 1 && flattenUnprofitableModules() > 0)
      dissolveUnprofitableModules();
    return;
  }

  partition();

  if (numTopModules() == 1 || numTopModules() == numLeafNodes()) {
    Console::detail(1, "trivial partition, skipping hierarchical search");
    return;
  }

  if (numTopModules() > m_config.preferredNumberOfModules) {
    findHierarchicalSuperModules();
  }

  if (m_config.onlySuperModules) {
    removeSubModules(true);
    scoreTree();
    return;
  }

  if (m_config.fastHierarchicalSolution >= 2) {
    // FIXME Calculate individual module codelengths and store on the modules?
    return;
  }

  // The recursive search below starts over from the super modules and can end above the
  // super-level tree it threw away. Keep that tree and its codelength to fall back on.
  LeafPaths superLevelTree;
  double superLevelCodelength = 0.0;
  if (m_config.fastHierarchicalSolution == 0) {
    superLevelCodelength = m_hierarchicalCodelength;
    superLevelTree.reserve(numLeafNodes());
    for (InfomapLeafIterator it(&m_root, 1); !it.isEnd(); ++it)
      superLevelTree.add(*it, it.path());
    removeSubModules(true);
    scoreTree();
  }

  // The recursion searches a copy of one module at a time, and the largest can hold nearly
  // the whole network. The buffers of the search above are not used beside it.
  m_optimizer->releaseSearchBuffers();

  recursivePartition();
  dissolveUnprofitableModules();

  if (!superLevelTree.empty() && m_hierarchicalCodelength > superLevelCodelength + m_config.minimumCodelengthImprovement) {
    Console::detail(1, "recursive: codelength {} above the super-level tree's {}, restoring it", logText(m_hierarchicalCodelength), logText(superLevelCodelength));
    initTree(superLevelTree.toNodePaths());
  }
}

unsigned int PartitionSearch::findHierarchicalSuperModules()
{
  unsigned int numLevelsCreated = 0;
  double oldIndexLength = getIndexCodelength();
  double hierarchicalCodelength = getCodelength();
  double workingHierarchicalCodelength = hierarchicalCodelength;

  const unsigned int prefBaseDepth = depthOfFirstLeaf(); // Depth before super levels are added

  if (!haveModules())
    throw std::logic_error("Trying to find hierarchical super modules without any modules");

  std::vector<std::string> prettyCompression;
  auto progress = Console().progress("Super-level");
  progress.update("working…");

  // Add index codebooks as long as the code gets shorter
  do {
    Console::detail(1, "super iter {}: searching {} modules", numLevelsCreated + 1, numTopModules());
    // The two-level search has done this search already if it ended on merging no super modules
    const bool haveSearch = m_haveSuperModuleSearch && m_superModuleSearch.superModules.size() == numTopModules();
    const SuperModuleSearch search = haveSearch ? std::move(m_superModuleSearch) : searchSuperModules();
    m_haveSuperModuleSearch = false;
    double superCodelength = search.codelength;
    double superIndexCodelength = search.indexCodelength;

    unsigned int numSuperModules = search.numSuperModules;
    bool trivialSolution = numSuperModules == 1 || numSuperModules == numTopModules();

    if (trivialSolution) {
      Console::detail(1, "super: no non-trivial super modules found");
      break;
    }

    // Bias the super-level accept test by the depth it would create.
    const double superPrefBias = m_config.twoLevel
        ? 0.0
        : prefLevelsBias(m_config.preferredNumberOfLevels, m_config.preferredNumberOfLevelsStrength, prefBaseDepth + numLevelsCreated + 1);
    bool improvedCodelength = superCodelength < oldIndexLength - m_config.minimumCodelengthImprovement + superPrefBias;
    if (!improvedCodelength) {
      Console::detail(1, "super: index codebook not improved over one-level");
      break;
    }

    workingHierarchicalCodelength += superCodelength - oldIndexLength;

    const double superCompression = hierarchicalCodelength < 1e-16 ? 0.0 : (hierarchicalCodelength - workingHierarchicalCodelength) / hierarchicalCodelength * 100;
    prettyCompression.push_back(logPercent(superCompression));
    if (isLogVisible())
      progress.update(fmt::format(FMT_STRING("working… codelength {} · {} top modules"), logText(workingHierarchicalCodelength), numSuperModules));
    Console::detail(1, "super iter {}: found {} super modules, codelength {:g} + {:g} + {:g} = {:g}", numLevelsCreated + 1, numSuperModules, superIndexCodelength, superCodelength - superIndexCodelength, workingHierarchicalCodelength - superCodelength, workingHierarchicalCodelength);

    // Merge current top modules to two-level solution found by the search for super modules.
    setActiveNetworkFromChildrenOfRoot();
    initPartitionFrom(search.superModules);

    // Consolidate the dynamic modules without replacing any existing ones.
    consolidateModules(false);

    // Both numbers are index codelengths: the objective now has the codelength of the whole
    // module network, which is another quantity.
    Console::detail(1, "super: consolidated {} modules, index codelength {:g} {} {:g}", numTopModules(), oldIndexLength, Console::arrow(), superIndexCodelength);

    hierarchicalCodelength = workingHierarchicalCodelength;
    oldIndexLength = superIndexCodelength;

    ++numLevelsCreated;

    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

  } while (m_numNonTrivialTopModules > 1);

  // Restore the temporary transformation of flow to enter flow on super modules
  resetFlowOnModules();

  if (isLogVisible())
    progress.finish(fmt::format(FMT_STRING("{} {} codelength {}, {} top modules"), compressionSummary(prettyCompression), Console::arrow(), logText(hierarchicalCodelength), numTopModules()));
  Console::detail(1, "super-level: added {} levels, codelength {}", numLevelsCreated, logText(hierarchicalCodelength));

  // Calculate and store hierarchical codelengths
  scoreTree();
  checkInvariants(m_root, "the super-module search");

  return numLevelsCreated;
}

} // namespace infomap
