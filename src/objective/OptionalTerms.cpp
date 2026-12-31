/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "OptionalTerms.h"
#include "../network/StateNetwork.h"

#include <algorithm>

namespace infomap {

double entropyBiasSampleSize(const StateNetwork& network, bool undirectedLinks)
{
  return undirectedLinks ? std::max<double>(network.sumWeightedDegree(), network.sumDegree())
                         : std::max<double>(network.sumLinkWeight(), network.numLinks());
}

} // namespace infomap
