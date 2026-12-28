/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartialSeed.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <unordered_map>

namespace infomap {

namespace {

  // The share of the units that get a module each. The result is as good for anything between 0.25
  // and 0.5, and worse above 0.6, where too little stays.
  constexpr double releasedShare = 0.40;

  // The share of the link flow of each unit that leaves its module. A unit without links has
  // nothing that holds it, so it gets 1.
  IdVector<double> loosenessOf(const ColumnarLevel& units, const IdVector<int>& module)
  {
    IdVector<double> looseness(units.n, 1.0);
    for (int unit = 0; unit < units.n; ++unit) {
      double total = 0.0, leaving = 0.0;
      const auto add = [&](int neighbour, double flow) {
        total += flow;
        if (module[neighbour] != module[unit])
          leaving += flow;
      };
      for (const auto k : rowPositions(units.outStart, unit))
        add(units.outTarget[k], units.outFlow[k]);
      for (const auto k : rowPositions(units.inStart, unit))
        add(units.inTarget[k], units.inFlow[k]);
      if (total > 0.0)
        looseness[unit] = leaving / total;
    }
    return looseness;
  }

} // namespace

IdVector<int> partialSeed(const ColumnarLevel& units, const IdVector<int>& module)
{
  const IdVector<double> looseness = loosenessOf(units, module);
  IdVector<int> loosestFirst(units.n);
  std::iota(loosestFirst.begin(), loosestFirst.end(), 0);
  std::stable_sort(loosestFirst.begin(), loosestFirst.end(), [&](int a, int b) { return looseness[a] > looseness[b]; });
  IdVector<char> isReleased(units.n, 0);
  const auto numReleased = std::llround(releasedShare * units.n);
  for (int i = 0; i < numReleased; ++i)
    isReleased[loosestFirst[i]] = 1;

  // The modules that keep units come first, so that no number reaches the number of units
  IdVector<int> seed(units.n, -1);
  std::unordered_map<int, int> newId;
  for (int unit = 0; unit < units.n; ++unit)
    if (!isReleased[unit])
      seed[unit] = newId.emplace(module[unit], static_cast<int>(newId.size())).first->second;
  int next = static_cast<int>(newId.size());
  for (int unit = 0; unit < units.n; ++unit)
    if (isReleased[unit])
      seed[unit] = next++;
  return seed;
}

} // namespace infomap
