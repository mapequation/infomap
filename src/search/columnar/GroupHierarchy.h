/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef GROUP_HIERARCHY_H_
#define GROUP_HIERARCHY_H_

#include "FlowGraph.h"
#include "GroupMover.h"
#include "../../core/IdVector.h"

#include <cstdint>
#include <vector>

namespace infomap {

/**
 * The units of all levels of a hierarchy, from the nodes to the top modules. All nodes are at the same
 * depth. A module with a single module in it is only there to keep it so. It has no codelength, and is
 * left out of the tree that is made of the hierarchy.
 */
class GroupHierarchy {
public:
  explicit GroupHierarchy(FlowGraph nodes) { m_levels.push_back(std::move(nodes)); }

  // The nodes are on level 0, and the modules on the levels from 1 up to topLevel()
  int topLevel() const { return static_cast<int>(m_moduleOf.size()); }
  const FlowGraph& level(int k) const { return m_levels[static_cast<std::size_t>(k)]; }
  FlowGraph& nodes() { return m_levels.front(); }
  // The module on level k + 1 of each unit of level k
  const IdVector<int>& moduleOf(int k) const { return m_moduleOf[static_cast<std::size_t>(k)]; }
  static UnitKind kindOf(int level) { return level == 0 ? UnitKind::nodes : UnitKind::modules; }

  double codelength() const;
  // The part of it that is for the root and the modules from this level and up
  double codelengthFrom(int level) const;

  // Put the units of level k in these modules, which stay in the modules above that the units had.
  // For the top modules that adds a level.
  void setModules(int k, UnitModules modules);
  // Set the modules of the units of all levels, where some modules can be without units
  void setAllModules(std::vector<IdVector<int>> moduleOf);

  // Take the levels above level k off, or put them back
  struct UpperLevels {
    std::vector<FlowGraph> levels;
    std::vector<IdVector<int>> moduleOf;
  };
  UpperLevels takeLevelsAbove(int k);
  void addLevels(UpperLevels upper);

  // Take away modules between other modules where that makes the codelength shorter. A module that is
  // alone in another one has no codelength of its own. It can only be taken away for the module above,
  // which leaves the steps after that fewer levels to move units between, so that is for the last time.
  enum class LoneModules : std::uint8_t { keep,
                                          dissolve };
  void dissolveModules(LoneModules loneModules = LoneModules::keep);
  // Make one module of nodes of all that a module has in it where that makes the codelength shorter
  void joinModules();

  // Number the units of all levels in the order of their paths from the root, so that those that are
  // used together are close in memory. Returns the old number of each node.
  IdVector<int> sortByPath();

private:
  bool dissolveModules(int k, LoneModules loneModules);
  void countUnits(int k);
  void rebuild();

  std::vector<FlowGraph> m_levels;
  std::vector<IdVector<int>> m_moduleOf;
};

// What a module adds to the codelength, with its codeword in the codebook above it. With modules that is
// zero if there is a single one of them in it.
double codelengthOfModule(const FlowGraph& modules, int module, UnitKind kindOfUnits);

} // namespace infomap

#endif // GROUP_HIERARCHY_H_
