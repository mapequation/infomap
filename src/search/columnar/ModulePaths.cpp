/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ModulePaths.h"

#include <algorithm>
#include <cstddef>
#include <map>

namespace infomap {

namespace {

  bool addModulesOfTopLeafNodes(ModulePaths& paths)
  {
    int nextId = 0;
    for (const auto& path : paths)
      for (const int id : path)
        nextId = std::max(nextId, id + 1);
    bool isAnyAdded = false;
    for (auto& path : paths) {
      if (path.empty()) {
        path.push_back(nextId++);
        isAnyAdded = true;
      }
    }
    return isAnyAdded;
  }

  void setDepth(std::vector<int>& path, std::size_t depth)
  {
    const int lowest = path.back(); // A copy, as resize() can move the numbers
    path.resize(depth, lowest);
  }

} // namespace

bool haveAnyModule(const ModulePaths& paths)
{
  return std::any_of(paths.begin(), paths.end(), [](const std::vector<int>& path) { return !path.empty(); });
}

std::vector<int> padToLongest(ModulePaths& paths)
{
  addModulesOfTopLeafNodes(paths);
  std::size_t longest = 0;
  for (const auto& path : paths)
    longest = std::max(longest, path.size());
  std::vector<int> numAdded;
  numAdded.reserve(paths.size());
  for (auto& path : paths) {
    numAdded.push_back(static_cast<int>(longest - path.size()));
    setDepth(path, longest);
  }
  return numAdded;
}

bool fitToMostCommonDepth(ModulePaths& paths)
{
  const bool isAnyAdded = addModulesOfTopLeafNodes(paths);
  std::map<std::size_t, std::size_t> numWithDepth;
  for (const auto& path : paths)
    ++numWithDepth[path.size()];
  if (numWithDepth.size() <= 1)
    return isAnyAdded;
  // The smallest depth on a tie, as a module with one child costs something
  const auto mostCommon = std::max_element(numWithDepth.begin(), numWithDepth.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
  for (auto& path : paths)
    setDepth(path, mostCommon->first);
  return true;
}

} // namespace infomap
