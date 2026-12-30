/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PerLevelCodelength.h"
#include "../core/InfoNode.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <iomanip>
#include <ostream>
#include <string>
#include <vector>

namespace infomap {

namespace {

  void addLevelsBelow(const ModuleNode& parent, unsigned int level, std::vector<PerLevelStat>& levels)
  {
    if (levels.size() < level + 1)
      levels.resize(level + 1);

    // Classify each child on its own rather than reading the first one and assuming the
    // rest match. A module with both kinds of child made this crash or lie depending on
    // which came first: a leaf after a sub-module was recursed into, dereferencing
    // its null firstChild, while a leaf *before* one returned early and dropped every
    // remaining sub-module subtree from the report.
    const auto numLeafChildren = static_cast<unsigned int>(std::count_if(parent.begin(), parent.end(), [](const InfoNode& child) { return child.isLeaf(); }));
    const unsigned int numModuleChildren = parent.childDegree() - numLeafChildren;

    if (numLeafChildren > 0) {
      levels[level].numLeafNodes += numLeafChildren;
      // The codelength of coding these leaves belongs to this level. Charged once even
      // when sub-modules sit alongside them, since it is the parent's own codelength.
      levels[level].leafLength += parent.codelength;
    }

    if (numModuleChildren == 0)
      return;

    levels[level].numModules += numModuleChildren;
    if (numLeafChildren == 0)
      levels[level].indexLength += parent.codelength;

    for (auto& module : parent) {
      if (module.isLeaf())
        continue;
      addLevelsBelow(module.asModule(), level + 1, levels);
    }
  }

} // namespace

std::vector<PerLevelStat> perLevelCodelength(const ModuleNode& root)
{
  std::vector<PerLevelStat> levels;
  addLevelsBelow(root, 0, levels);
  return levels;
}

void printPerLevelCodelength(const std::vector<PerLevelStat>& levels, std::ostream& out)
{
  unsigned int numLevels = static_cast<unsigned int>(levels.size());

  std::vector<std::vector<std::string>> rows;
  rows.reserve(numLevels + 1);
  unsigned int sumNumModules = 0;
  unsigned int sumNumLeafNodes = 0;
  double sumAverageChildDegree = 0.0;
  double sumIndexLengths = 0.0;
  double sumLeafLengths = 0.0;
  double sumCodelengths = 0.0;
  for (unsigned int i = 0; i < numLevels; ++i) {
    double averageChildDegree = levels[i].numNodes();
    if (i > 0 && levels[i - 1].numModules > 0) {
      averageChildDegree = levels[i].numNodes() * 1.0 / levels[i - 1].numModules;
    }
    sumNumModules += levels[i].numModules;
    sumNumLeafNodes += levels[i].numLeafNodes;
    sumAverageChildDegree += averageChildDegree * levels[i].numNodes();
    sumIndexLengths += levels[i].indexLength;
    sumLeafLengths += levels[i].leafLength;
    sumCodelengths += levels[i].codelength();
    rows.push_back({
        fmt::to_string(i + 1),
        fmt::to_string(levels[i].numModules),
        fmt::to_string(levels[i].numLeafNodes),
        text::toPrecision(averageChildDegree, 2, true),
        Console::fixed(levels[i].indexLength),
        Console::fixed(levels[i].leafLength),
        Console::fixed(levels[i].codelength()),
    });
  }
  const unsigned int sumNumNodes = sumNumModules + sumNumLeafNodes;
  rows.push_back({
      "Total",
      fmt::to_string(sumNumModules),
      fmt::to_string(sumNumLeafNodes),
      sumNumNodes > 0 ? text::toPrecision(sumAverageChildDegree / sumNumNodes, 2, true) : "0",
      Console::fixed(sumIndexLengths),
      Console::fixed(sumLeafLengths),
      Console::fixed(sumCodelengths),
  });
  out << "\nLevels\n";
  out << "  Level  Modules  Leaves  Avg children  Module bits  Leaf bits  Total bits\n";
  for (const auto& row : rows) {
    out << "  " << std::setw(5) << row[0]
        << "  " << std::setw(7) << row[1]
        << "  " << std::setw(6) << row[2]
        << "  " << std::setw(12) << row[3]
        << "  " << std::setw(11) << row[4]
        << "  " << std::setw(9) << row[5]
        << "  " << std::setw(10) << row[6] << "\n";
  }
}

} // namespace infomap
