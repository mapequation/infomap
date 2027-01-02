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
#include <array>
#include <cstddef>
#include <iomanip>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  void addLevelsBelow(const InfoNode& parent, unsigned int level, std::vector<PerLevelStat>& levels)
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
      levels[level].leafLength += parent.codelength();
    }

    if (numModuleChildren == 0)
      return;

    levels[level].numModules += numModuleChildren;
    if (numLeafChildren == 0)
      levels[level].indexLength += parent.codelength();

    for (auto& module : parent) {
      if (module.isLeaf())
        continue;
      addLevelsBelow(module, level + 1, levels);
    }
  }

  // The columns of the table, as text
  using Row = std::array<std::string, 7>;

  Row makeRow(std::string name, const PerLevelStat& stat, double codelength, std::string averageChildDegree)
  {
    return { {
        std::move(name),
        fmt::to_string(stat.numModules),
        fmt::to_string(stat.numLeafNodes),
        std::move(averageChildDegree),
        Console::fixed(stat.indexLength),
        Console::fixed(stat.leafLength),
        Console::fixed(codelength),
    } };
  }

  void printRow(const Row& row, std::ostream& out)
  {
    out << "  " << std::setw(5) << row[0]
        << "  " << std::setw(7) << row[1]
        << "  " << std::setw(6) << row[2]
        << "  " << std::setw(12) << row[3]
        << "  " << std::setw(11) << row[4]
        << "  " << std::setw(9) << row[5]
        << "  " << std::setw(10) << row[6] << "\n";
  }

} // namespace

std::vector<PerLevelStat> perLevelCodelength(const InfoNode& root)
{
  std::vector<PerLevelStat> levels;
  addLevelsBelow(root, 0, levels);
  return levels;
}

void printPerLevelCodelength(const std::vector<PerLevelStat>& levels, std::ostream& out)
{
  out << "\nLevels\n";
  out << "  Level  Modules  Leaves  Avg children  Module bits  Leaf bits  Total bits\n";

  PerLevelStat total;
  double codelength = 0.0;
  double sumAverageChildDegree = 0.0;
  for (std::size_t i = 0; i < levels.size(); ++i) {
    const auto& level = levels[i];
    const unsigned int numParents = i > 0 && levels[i - 1].numModules > 0 ? levels[i - 1].numModules : 1;
    const double averageChildDegree = static_cast<double>(level.numNodes()) / numParents;
    printRow(makeRow(fmt::to_string(i + 1), level, level.codelength(), text::toFixed(averageChildDegree, 2)), out);

    total.numModules += level.numModules;
    total.numLeafNodes += level.numLeafNodes;
    total.indexLength += level.indexLength;
    total.leafLength += level.leafLength;
    codelength += level.codelength();
    sumAverageChildDegree += averageChildDegree * level.numNodes();
  }
  printRow(makeRow("Total", total, codelength, total.numNodes() > 0 ? text::toFixed(sumAverageChildDegree / total.numNodes(), 2) : "0"), out);
}

} // namespace infomap
