/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "EntropyBiasCorrection.h"
#include "StackCodelength.h"
#include "../core/ColumnarStack.h"

#include <algorithm>
#include <cmath>

namespace infomap {

EntropyBiasCorrection::EntropyBiasCorrection(double multiplier, double totalDegree)
    // Without links there is no sample to correct for
    : m_costPerParameter(totalDegree > 0.0 ? multiplier / (2.0 * totalDegree * std::log(2.0)) : 0.0)
{
}

double EntropyBiasCorrection::termOf(const ColumnarStack& stack, StackBreakdown* breakdown) const
{
  // Every node but the root is a child once
  long long numParameters = 0;
  for (int k = 0; k < stack.numLevels(); ++k)
    numParameters += stack.size(k);
  --numParameters; // The root
  for (int k = stack.topLevel(); k >= 1 && stack.size(k) == 1; --k)
    --numParameters;

  if (breakdown != nullptr) {
    for (int k = 1; k < stack.numLevels(); ++k) {
      for (const int parent : stack.assign(k - 1))
        breakdown->moduleTerm[k][parent] += m_costPerParameter;
      if (stack.size(k) == 1)
        breakdown->moduleTerm[k][0] -= m_costPerParameter;
    }
    breakdown->rootTerm += m_costPerParameter * (stack.size(stack.topLevel()) - 1);
  }
  return m_costPerParameter * static_cast<double>(std::max(numParameters, 0LL));
}

} // namespace infomap
