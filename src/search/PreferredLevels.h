/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PREFERRED_LEVELS_H_
#define PREFERRED_LEVELS_H_

#include "../config/Config.h"

namespace infomap {

// Depth-prior bias (bits) for a hierarchy-stage accept test: the log-odds of a
// Bernoulli depth prior, added to the codelength comparison. > 0 below the target
// depth (toward deeper), < 0 above. Disabled for target 0 or strength <= 0 (a
// negative would invert it; the public Config field is binding-settable).
inline double prefLevelsBias(unsigned int target, double strength, unsigned int currentDepth)
{
  if (target == 0 || strength <= 0.0)
    return 0.0;
  constexpr double ln2 = 0.6931471805599453;
  const double delta = static_cast<double>(static_cast<int>(target) - static_cast<int>(currentDepth));
  return strength * (delta + 0.5) / ln2;
}

// Whether the settings ask for a number of levels, which prefLevelsBias() works towards
inline bool prefersNumberOfLevels(const Config& config)
{
  return config.preferredNumberOfLevels > 0 && config.preferredNumberOfLevelsStrength > 0.0;
}

} // namespace infomap

#endif // PREFERRED_LEVELS_H_
