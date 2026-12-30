/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SUB_MODULE_SEARCH_H_
#define SUB_MODULE_SEARCH_H_

#include "../../core/FlowData.h"

#include <exception>
#include <vector>

namespace infomap {

class InfoNode;
class ModuleNode;
class PartitionSearch;
class PartitionTree;

/**
 * Searches within each top module for the sub-modules that coarse-tuning moves.
 *
 * Tuning leaves many modules as they were, so it remembers what it found and searches only
 * the modules that have changed since.
 */
class SubModuleSearch {
public:
  explicit SubModuleSearch(PartitionSearch& search);

  struct Module {
    unsigned int start; // Of its leaf nodes in the lists for all modules
    unsigned int size;
    unsigned int numSubModules;
    FlowData data;
  };

  // Shared between threads in the main search
  void searchTopModules();

  // The modules that were searched
  const std::vector<Module>& modules() const noexcept { return m_found.modules; }

  // Numbered over all modules, by the index of the leaf node. Empty before a search.
  std::vector<unsigned int> subModuleOfEachLeaf() const { return m_found.subModuleOfEachLeaf(); }

  // Tell each leaf node which sub-module it was last found in, if any
  void storeInLeafNodes() const;

  void clear() { m_found = {}; }

private:
  // The leaf nodes are listed module by module, in the order of the tree
  struct Found {
    std::vector<Module> modules;
    std::vector<unsigned int> leaves;
    std::vector<unsigned int> subModules;

    std::vector<unsigned int> subModuleOfEachLeaf() const;
  };

  // The leaf nodes of the modules, before any sub-module is found
  Found listModules(const std::vector<ModuleNode*>& modules) const;

  // Search the modules in the places given, each by one thread
  void searchInParallel(const std::vector<ModuleNode*>& modules, const std::vector<unsigned int>& toSearch, Found& searched) const;

  // Whether this search is a large part of a recursive search that other threads take part in
  bool hasIdleThreads() const;

  // Search each of the modules in a task, and wait for them
  void spawnSearches(const std::vector<ModuleNode*>& modules, const std::vector<unsigned int>& toSearch, Found& searched, std::vector<std::exception_ptr>& errors) const;

  // Search within one module, with any exception kept as the error
  void searchModule(ModuleNode& module, Module& found, Found& searched, std::exception_ptr& error) const noexcept;

  void prefetchLeafNodes(const unsigned int* leaves, unsigned int numLeaves) const;

  /**
   * Fill in the sub-modules of the modules that the last search had as they are now.
   * @return the places of the modules left to search
   */
  std::vector<unsigned int> reuseSubModules(const std::vector<ModuleNode*>& modules, Found& searched);

  /**
   * Partition a module on its own and write the sub-module found for each of its children,
   * from zero, in their order.
   * @return the number of sub-modules
   */
  unsigned int findSubModules(ModuleNode& module, unsigned int* subModules) const;

  PartitionSearch& m_search;
  PartitionTree& m_tree;
  Found m_found;
};

} // namespace infomap

#endif // SUB_MODULE_SEARCH_H_
