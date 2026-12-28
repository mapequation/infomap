/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARSTACK_H_
#define COLUMNARSTACK_H_

#include "ColumnarBoundaryFlow.h"
#include "ColumnarLevel.h"
#include "ColumnarStackJournal.h"
#include "IdVector.h"

#include <cstdint>
#include <vector>

namespace infomap {

/**
 * The hierarchy that the columnar search works on: the leaf level and levels of modules on top of
 * each other, where every leaf node is at the same depth.
 *
 * assign(k) has the module in level k + 1 of each unit in level k. Each level is what
 * ColumnarBoundaryFlow::aggregate makes of the level below it. That depends only on which leaf nodes
 * a module has. So an edit that regroups units within the parents of their modules leaves the
 * levels above it valid, and after any other edit reaggregateFrom() makes them again.
 *
 * The stack is a value, which a search copies to keep a partition. The leaf level is the largest
 * object of a run, so the stack and its copies refer to one that somebody else owns.
 *
 * To try edits that may turn out worse, make an Attempt first.
 */
class ColumnarStack {
public:
  /**
   * The edits of a stack from here on are undone when this goes out of scope, unless keep() is
   * called. Attempts can be nested. A stack must not be replaced or moved during one.
   */
  class Attempt {
  public:
    explicit Attempt(ColumnarStack& stack);
    ~Attempt();
    Attempt(const Attempt&) = delete;
    Attempt& operator=(const Attempt&) = delete;

    void keep();
    void undo();

  private:
    ColumnarStack* m_stack; // Null when the attempt has ended
  };

  // The leaf level and the flow model. Both must outlive the stack and its copies.
  void bind(const ColumnarLevel& leaves, const ColumnarBoundaryFlow& flow);

  // A number for the content. An edit takes one that no stack has had, a copy keeps it, and to undo
  // edits gives the earlier one back. So a value that was computed from the content can be used
  // again as long as the number is the same.
  std::uint64_t version() const { return m_content.version; }
  // The same for the lowest modules alone
  std::uint64_t leafPartitionVersion() const { return m_content.leafVersion; }

  int numLevels() const { return static_cast<int>(m_content.levels.size()); } // With the leaf level
  int topLevel() const { return numLevels() - 1; }
  bool hasModules() const { return numLevels() >= 2; }
  int numTopModules() const { return hasModules() ? m_content.levels.back().n : 0; }

  const ColumnarLevel& level(int k) const { return k == 0 ? *m_leaves : m_content.levels[k]; }
  int size(int k) const { return level(k).n; }
  const IdVector<int>& assign(int k) const { return m_content.assign[k]; }
  int parent(int k, int unit) const { return m_content.assign[k][unit]; }
  int leafModule(int leaf) const { return parent(0, leaf); }

  // Edits that change the number of levels

  void clear();
  // One level of modules
  void setFlat(IdVector<int> moduleOfLeaf, int numModules);
  // Remove all modules but the lowest
  void keepBottomLevel();
  /**
   * The levels of a tree, given as the path of modules from the top to each leaf node. The numbers
   * in the paths need not be in sequence.
   * @return false, with the stack as it was, if the leaf nodes are not all at the same depth
   */
  bool setFromLeafPaths(const std::vector<std::vector<int>>& leafPaths);
  // Modules of the top modules
  void pushLevel(IdVector<int> moduleOfTop, int numModules);
  // Modules between level k and level k + 1: the new module of each unit in level k, and the
  // module in the old level k + 1 of each new module
  void insertLevel(int k, IdVector<int> assign, int numModules, IdVector<int> parents);
  // Units in modules of level k get the parents of those modules instead
  void removeLevel(int k);

  // Edits that keep the number of levels

  // Regroup the units of level k. The parents of the modules stay, so unless these are the top
  // modules there must be as many as before.
  void setModules(int k, IdVector<int> assign, int numModules);
  // The same with new parents. Unless each unit has the grandparent it had, reaggregateFrom(k + 1)
  // is needed after it.
  void setModules(int k, IdVector<int> assign, int numModules, IdVector<int> parents);
  // Change only which modules the units of level k are in
  void setParents(int k, IdVector<int> parents);
  // Make the levels above level k again. Modules without units are removed, and the others keep
  // their order. Returns how many were removed.
  int reaggregateFrom(int k);

  bool hasOpenAttempt() const { return m_journal.isOpen(); }

private:
  void aboutToChangeLevels();
  void replaceAssign(int k, IdVector<int> assign);
  void makeLevelAbove(int k, int numModules);
  int removeEmptyModules(int k);

  const ColumnarLevel* m_leaves = nullptr;
  const ColumnarBoundaryFlow* m_flow = nullptr;
  StackContent m_content;
  StackJournal m_journal;
};

} // namespace infomap

#endif // COLUMNARSTACK_H_
