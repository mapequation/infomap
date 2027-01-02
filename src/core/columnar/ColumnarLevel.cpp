/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarLevel.h"

#include <cstddef>
#include <numeric>

namespace infomap {

void ColumnarLevel::fillIncomingLinks()
{
  // A level is kept, so it keeps no memory that is left from adding the links one by one
  outTarget.shrink_to_fit();
  outFlow.shrink_to_fit();

  const std::size_t numUnits = outStart.size() - 1;
  inStart.assign(numUnits + 1, 0);
  for (const int target : outTarget)
    ++inStart[target + 1];
  std::partial_sum(inStart.begin(), inStart.end(), inStart.begin());

  inTarget.assign(outTarget.size(), 0);
  inFlow.assign(outTarget.size(), 0.0);
  IdVector<int> next(inStart.begin(), inStart.end() - 1);
  for (std::size_t source = 0; source < numUnits; ++source) {
    for (const auto link : rowPositions(outStart, source)) {
      const int place = next[outTarget[link]]++;
      inTarget[place] = static_cast<int>(source);
      inFlow[place] = outFlow[link];
    }
  }
}

} // namespace infomap
