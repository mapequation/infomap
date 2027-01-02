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
#include "../../core/FlowData.h"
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

  // What the code has to get shorter than to have improved on this codelength. That it does not get
  // longer is not enough: with a threshold of 0 the search would otherwise go on forever where the
  // one-level codelength is 0 to rounding, as it can be in a search for super modules.
  double codelengthToBeat(double codelength) const;

  // Two modules can only merge into one, which the one-level codelength already covers
  bool canHaveSuperModules() const noexcept { return m_tree.numTopModules() > 2; }

  void logStep(SearchProgress& progress, double codelengthBefore) const;
  void logResult(SearchProgress& progress) const;

  // --- Find ---

  // Find modules to tune, from the leaf nodes or the modules that they are in
  void findTopModules();

  // Move the nodes between modules, then the modules, and so on, as long as the code gets shorter
  void findTopModulesRepeatedly();

  // Whether the top modules were given to the search, and not built by it
  bool startsFromGivenModules() const;

  // Make the top modules the nodes to move, or the leaf nodes if there are no modules, and put each
  // in a module of its own
  void startPass();

  // Whether to make tree nodes of the modules that a pass put the top modules in
  bool isPassWorthKeeping() const;
  void undoPass();

  // Whether the first pass over the leaf nodes has found little of the structure
  bool shouldSearchAboveTopModules() const;

  // The modules that a search above the top modules finds, as the module of each leaf node,
  // and the codelength of this search with them as its modules. Without modules if the
  // search finds none above the top modules.
  struct ModulesAbove {
    std::vector<unsigned int> modules;
    unsigned int numModules = 0;
    double codelength = std::numeric_limits<double>::infinity();
  };
  ModulesAbove searchAboveTopModules();

  void replaceTopModulesBy(const ModulesAbove& above);
  void findTopModulesWithinLayers();
  void findTopModulesSimplified();

  // --- Between the steps ---

  // Number the top modules in their order
  void numberTopModules() noexcept;
  // The same, and the number of the module that each leaf node is in
  std::vector<unsigned int> topModuleOfEachLeaf();

  // The module that the optimizer has each node of the active network in
  std::vector<unsigned int> moduleOfEachActiveNode() const;

  // Start from the leaf nodes again, each in the top module it is in
  void moveLeafNodesToTopModules();

  // Replace the modules of the tree with those that the optimizer has for the leaf nodes. Where the
  // invariants are checked, an error names the step that gave them.
  void rebuildTopModules(const char* step);

  // Tuning starts from a tree with one level of modules. Throws if it has another number.
  void requireTwoLevelTree(const char* function) const;

  // --- Tune ---

  // Fine-tune and coarse-tune in turn, as long as the code gets shorter
  void tuneTopModules(SearchProgress& progress);
  void tuneAndMerge(const char* name, unsigned int (TwoLevelSearch::*tune)());

  // Move the leaf nodes again. Returns the number of effective core loops.
  unsigned int fineTune();

  // After a fine-tuning, let the next one visit only the leaf nodes in or beside a module
  // that has changed since, and those that the last one did not settle.
  void leaveOutSettledLeafs();
  void rememberFineTuned();

  // Split every module in sub-modules, and move those. Returns the number of effective core loops.
  unsigned int coarseTune();

  void replaceTopModulesBySubModules();

  // The modules that the sub-modules were in, to start moving them from
  struct FormerModules {
    std::vector<unsigned int> modules; // Of each sub-module
    std::vector<FlowData> flow; // Of each module
  };
  FormerModules formerModules() const;

  /**
   * Merge the modules that the super-module search puts in the same super module,
   * one super module at a time, where the merged module shortens the two-level code.
   * A multilevel search keeps the super modules that code shorter as a level above
   * their modules.
   * @return the number of super modules merged into one module
   */
  unsigned int mergeSuperModules();
  unsigned int mergeWhereShorter(const SuperModules& found);

  // --- End ---

  // Let the recursive search know the sub-modules that the last coarse-tuning found
  void passOnSubModules();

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

  // The same for a tree where the leaf modules can lie at different depths
  void indexLeafModules() noexcept;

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
