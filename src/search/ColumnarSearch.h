/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNAR_SEARCH_H_
#define COLUMNAR_SEARCH_H_

#include "../core/ColumnarLevel.h"
#include "../network/ClusterMap.h"

#include <memory>
#include <vector>

namespace infomap {

struct Config;
class ColumnarHierarchy;
class ColumnarProblem;
class PartitionSearch;

struct StackBreakdown;

// What the columnar searches of a run read of the network. It is made once, and all trials
// borrow it, also those that run in parallel: the leaf level is the largest allocation of a run.
struct ColumnarInput {
  ColumnarLevel leaves;
  double totalDegree = 0.0; // The divisor of the entropy bias correction
};

/**
 * Searches with the columnar engine (--columnar) instead of the object-oriented one, for a
 * PartitionSearch that has the leaf nodes and gets the tree that is found.
 *
 * The search works on the columnar stack, and only its result is made into a tree of InfoNodes,
 * with PartitionSearch::initTree(). The codelength of the stack is the one that counts. The
 * objective of the PartitionSearch would score the tree too, but only with the terms that it has:
 * it does not know the non-redundant code, and it has one codebook where the engine adds several.
 * So the codelength of every node of the tree is written from the stack.
 *
 * One is made for each run and each PartitionSearch.
 */
class ColumnarSearch {
public:
  ColumnarSearch(PartitionSearch& search, const ColumnarInput& input);
  ~ColumnarSearch();

  ColumnarSearch(const ColumnarSearch&) = delete;
  ColumnarSearch& operator=(const ColumnarSearch&) = delete;

  /**
   * Search for the best tree, from the leaf nodes or from the partition the tree has.
   * @param flatFirst grow the hierarchy from the best two-level partition instead of from fine
   * building blocks. Every other trial does.
   */
  void run(bool flatFirst);

  // Take the codelength from the tree as it is
  void scoreTree();

  // Write the codelength of each node of a tree that PartitionSearch::initTree() has made. The
  // codelength of the tree is left as it is.
  void scoreNodes();

  // ===================================================
  // After the trials, once for the best tree of the run
  // ===================================================

  /**
   * Run the two-level search of the trial with this seed. Returns its codelength, and the tree
   * if it is shorter than the codelength given.
   */
  double searchTwoLevel(unsigned long trialSeed, double codelengthToBeat, NodePaths& tree);

  /**
   * Deep repair of the best tree: run the expensive split discovery once, on the best
   * partition instead of in every trial. A no-op without an attribute correction.
   * @return whether the tree and its codelength were improved
   */
  bool repair(NodePaths& tree, double& codelength, bool freshDiscovery);

  /**
   * Dissolve the modules between the top and the leaf modules whose index codebook does not pay
   * for itself. The search keeps all leaf nodes on the same level, and this lets go of it.
   * @param treeIsInMemory whether the PartitionSearch has this very tree, which makes it cheaper
   * @return whether the tree and its codelength were improved. If so the PartitionSearch has the
   * new tree, scored.
   */
  bool dissolve(NodePaths& tree, double& codelength, bool treeIsInMemory);

  // What dissolve() would bring the tree of the last trial to, without doing it. The lowest
  // number if that is not known: the stack does not have the tree.
  double codelengthIfDissolved() const;

  // Of the last trial, or -1 if it did not need it
  double oneLevelCodelength() const noexcept { return m_oneLevelCodelength; }

  // Whether the search regrouped with force, which is the sign of a network where the repair
  // needs its fresh discovery also with one trial
  bool regroupEscalated() const noexcept { return m_regroupEscalated; }

  // The memory of the last trial
  void releaseStack();

private:
  using ModulePaths = std::vector<std::vector<int>>; // The modules of each leaf node, from the top

  ColumnarProblem makeProblem(unsigned long seed) const;
  std::unique_ptr<ColumnarHierarchy> makeStack(unsigned long seed) const;
  void addCorrections(ColumnarProblem& problem) const;
  bool seedFromTree(ColumnarHierarchy& stack, const NodePaths& tree) const;

  // ===================================================
  // The parts of run()
  // ===================================================

  bool initialPartition(ModulePaths& paths, bool& squared) const;
  void makeTree(const ColumnarHierarchy& stack);
  void putAllNodesInOneModule();

  // ===================================================
  // The parts of dissolve()
  // ===================================================

  bool dissolveNonRedundant(ColumnarHierarchy& stack, NodePaths& tree, double& codelength);
  bool liftDissolvedModules(const ColumnarHierarchy& stack);

  // ===================================================
  // The codelength of the tree
  // ===================================================

  double calcTreeCodelength();
  double calcTreeCodelengthWithObjective();
  ModulePaths modulePaths() const;
  bool writeNodeCodelengths(const ColumnarHierarchy& stack, const StackBreakdown& breakdown, const std::vector<int>& padDepth, double& padCharge);

  PartitionSearch& m_search;
  const Config& m_config;
  const ColumnarInput& m_input;

  // The stack of the last trial. It is kept, as dissolve() can go on from it when that trial is
  // the best one, which it is in a run with one trial.
  std::unique_ptr<ColumnarHierarchy> m_stack;
  bool m_stackHasTree = false;

  bool m_regroupEscalated = false;
  double m_oneLevelCodelength = -1.0; // -1 until it is needed. The same for all trials
  double m_seedCodelength = -1.0; // Of the initial partition, if the stack cannot hold it
};

} // namespace infomap

#endif // COLUMNAR_SEARCH_H_
