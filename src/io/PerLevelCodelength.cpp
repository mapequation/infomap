/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "../core/InfomapBase.h"
#include "../core/InfoNode.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <iomanip>
#include <ostream>
#include <string>
#include <vector>

namespace infomap {

unsigned int printPerLevelCodelength(const InfoNode& parent, std::ostream& out)
{
  std::vector<detail::PerLevelStat> perLevelStats;
  aggregatePerLevelCodelength(parent, perLevelStats);
  return printPerLevelCodelength(perLevelStats, out);
}

unsigned int printPerLevelCodelength(const std::vector<detail::PerLevelStat>& perLevelStats, std::ostream& out)
{
  unsigned int numLevels = static_cast<unsigned int>(perLevelStats.size());

  std::vector<std::vector<std::string>> rows;
  rows.reserve(numLevels + 1);
  unsigned int sumNumModules = 0;
  unsigned int sumNumLeafNodes = 0;
  double sumAverageChildDegree = 0.0;
  double sumIndexLengths = 0.0;
  double sumLeafLengths = 0.0;
  double sumCodelengths = 0.0;
  for (unsigned int i = 0; i < numLevels; ++i) {
    double averageChildDegree = perLevelStats[i].numNodes();
    if (i > 0 && perLevelStats[i - 1].numModules > 0) {
      averageChildDegree = perLevelStats[i].numNodes() * 1.0 / perLevelStats[i - 1].numModules;
    }
    sumNumModules += perLevelStats[i].numModules;
    sumNumLeafNodes += perLevelStats[i].numLeafNodes;
    sumAverageChildDegree += averageChildDegree * perLevelStats[i].numNodes();
    sumIndexLengths += perLevelStats[i].indexLength;
    sumLeafLengths += perLevelStats[i].leafLength;
    sumCodelengths += perLevelStats[i].codelength();
    rows.push_back({
        fmt::to_string(i + 1),
        fmt::to_string(perLevelStats[i].numModules),
        fmt::to_string(perLevelStats[i].numLeafNodes),
        io::toPrecision(averageChildDegree, 2, true),
        Console::fixed(perLevelStats[i].indexLength),
        Console::fixed(perLevelStats[i].leafLength),
        Console::fixed(perLevelStats[i].codelength()),
    });
  }
  const unsigned int sumNumNodes = sumNumModules + sumNumLeafNodes;
  rows.push_back({
      "Total",
      fmt::to_string(sumNumModules),
      fmt::to_string(sumNumLeafNodes),
      sumNumNodes > 0 ? io::toPrecision(sumAverageChildDegree / sumNumNodes, 2, true) : "0",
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
  return numLevels;
}

void aggregatePerLevelCodelength(const InfoNode& parent, std::vector<detail::PerLevelStat>& perLevelStat, unsigned int level)
{
  if (perLevelStat.size() < level + 1)
    perLevelStat.resize(level + 1);

  // Classify each child on its own rather than reading the first one and assuming the
  // rest match. A module with both kinds of child made this crash or lie depending on
  // which came first: a leaf after a sub-module was recursed into, dereferencing
  // its null firstChild, while a leaf *before* one returned early and dropped every
  // remaining sub-module subtree from the report.
  unsigned int numLeafChildren = 0;
  unsigned int numModuleChildren = 0;
  for (const auto& child : parent) {
    if (child.isLeaf())
      ++numLeafChildren;
    else
      ++numModuleChildren;
  }

  if (numLeafChildren > 0) {
    perLevelStat[level].numLeafNodes += numLeafChildren;
    // The codelength of coding these leaves belongs to this level. Charged once even
    // when sub-modules sit alongside them, since it is the parent's own codelength.
    perLevelStat[level].leafLength += parent.codelength;
  }

  if (numModuleChildren == 0)
    return;

  perLevelStat[level].numModules += numModuleChildren;
  if (numLeafChildren == 0)
    perLevelStat[level].indexLength += parent.codelength;

  for (auto& module : parent) {
    if (module.isLeaf())
      continue;
    if (module.getInfomapRoot() != nullptr)
      aggregatePerLevelCodelength(*module.getInfomapRoot(), perLevelStat, level + 1);
    else
      aggregatePerLevelCodelength(module, perLevelStat, level + 1);
  }
}

} // namespace infomap
