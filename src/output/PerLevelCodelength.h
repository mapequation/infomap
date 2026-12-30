/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PER_LEVEL_CODELENGTH_H_
#define PER_LEVEL_CODELENGTH_H_

#include <iosfwd>
#include <vector>

namespace infomap {

class InfoNode;
class ModuleNode;

// The modules and leaf nodes on one level of the tree, and what it costs to code them
struct PerLevelStat {
  double codelength() const noexcept { return indexLength + leafLength; }
  unsigned int numNodes() const noexcept { return numModules + numLeafNodes; }

  unsigned int numModules = 0;
  unsigned int numLeafNodes = 0;
  double indexLength = 0.0;
  double leafLength = 0.0;
};

// The levels of the tree below `root`, from the top
std::vector<PerLevelStat> perLevelCodelength(const ModuleNode& root);

// Print the levels as a table
void printPerLevelCodelength(const std::vector<PerLevelStat>& levels, std::ostream& out);

} // namespace infomap

#endif // PER_LEVEL_CODELENGTH_H_
