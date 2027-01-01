/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef TWO_LEVEL_SEARCH_H_
#define TWO_LEVEL_SEARCH_H_

#include "ModuleSnapshot.h"
#include "Optimizer.h"
#include "SubModuleSearch.h"
#include "SuperModules.h"
#include "../PartitionSearch.h"

#include <limits>
#include <utility>
#include <vector>

namespace infomap {

class SearchProgress;

/**
 * Finds the modules of a two-level tree.
 *
 * It moves the nodes between modules, then the modules, and so on, as long as the code gets
 * shorter. Where the first of those passes leaves a longer code than one module, it also
 * searches for modules above the ones that pass built, and goes on from them if they code
 * shorter. Then it tunes the result in turns: fine-tuning moves single nodes again, and
 * coarse-tuning moves parts of modules. At last it tries to merge modules that belong together.
 */
class TwoLevelSearch {
public:
  explicit TwoLevelSearch(PartitionSearch& search) : m_search(search), m_tree(search.tree()), m_config(search.getConfig()), m_subModules(search) {}

  // Start from the leaf nodes, or from the modules that they are in
  void run();

  // The super modules of the modules that run() ended with, if it searched for them and merged
  // none. Else empty.
  SuperModules takeSuperModules() { return std::move(m_superModules); }

private:
  bool isFullNetwork() const noexcept { return m_search.isMainSearch() && m_aggregationLevel == 0; }
  bool isFirstLoop() const noexcept { return m_tuneIterationIndex == 0 && isFullNetwork(); }
  SweepRules sweepRules();

  // --- Find ---

  void findTopModulesRepeatedly(unsigned int maxLevels);

  // The modules that a search above the top modules finds, as the module of each leaf node,
  // and the codelength of this search with them as its modules. Without modules if the
  // search finds none above the top modules.
  struct ModulesAbove {
    std::vector<unsigned int> modules;
    unsigned int numModules = 0;
    double codelength = std::numeric_limits<double>::infinity();
  };
  ModulesAbove searchAboveTopModules();

  // Replace the top modules with the given module of each leaf node
  void moveLeafNodesTo(const std::vector<unsigned int>& modules);
  void findTopModulesWithinLayers();
  void findTopModulesSimplified();

  // --- Between the steps ---

  // Number the top modules in their order
  void numberTopModules() noexcept;
  // The same, and the number of the module that each leaf node is in
  std::vector<unsigned int> topModuleOfEachLeaf();

  // Start from the leaf nodes again, each in the top module it is in
  void moveLeafNodesToTopModules();

  // Replace the modules of the tree with those that the optimizer has for the leaf nodes. Where the
  // invariants are checked, an error names the step that gave them.
  void rebuildTopModules(const char* step);

  // --- Tune ---

  // Fine-tune and coarse-tune in turn, as long as the code gets shorter
  void tuneTopModules(SearchProgress& progress);
  void tuneAndMerge(const char* name, unsigned int (TwoLevelSearch::*tune)());

  // Move the leaf nodes again. Returns the number of effective core loops.
  unsigned int fineTune();

  // After a fine-tuning, let the next one visit only the leaf nodes in or beside a module
  // that has changed since, and those that the last one did not settle.
  void leaveOutSettledLeafs(const std::vector<unsigned int>& modules);

  // Split every module in sub-modules, and move those. Returns the number of effective core loops.
  unsigned int coarseTune();

  /**
   * Merge the modules that the super-module search puts in the same super module,
   * one super module at a time, where the merged module shortens the two-level code.
   * A multilevel search keeps the super modules that code shorter as a level above
   * their modules.
   * @return the number of super modules merged into one module
   */
  unsigned int mergeSuperModules();

  // --- End ---

  // Whether to end with all nodes in one module instead
  bool isWorseThanOneModule() const;
  void putAllNodesInOneModule();

  // Set the index and the codelength of the modules, and the codelength of the tree
  void scoreTopModules();

  /**
   * Number the top modules in their order, and give each leaf node the index of its module.
   * @return false if a leaf node is not a child of a top module. The indices are then not
   * complete.
   */
  bool indexTwoLevelTree() noexcept;

  PartitionSearch& m_search;
  PartitionTree& m_tree;
  const Config& m_config;

  unsigned int m_tuneIterationIndex = 0;
  unsigned int m_aggregationLevel = 0;

  // What the last fine-tuning ended with, and the leaf nodes it left to visit. Any other leaf
  // node was weighed against its surroundings and stayed.
  struct FineTuned {
    ModuleSnapshot modules;
    std::vector<bool> isUnsettled;
  };
  FineTuned m_fineTuned;

  SubModuleSearch m_subModules;
  SuperModules m_superModules;
};

} // namespace infomap

#endif // TWO_LEVEL_SEARCH_H_
