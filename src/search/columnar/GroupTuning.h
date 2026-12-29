/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef GROUP_TUNING_H_
#define GROUP_TUNING_H_

#include "GroupHierarchy.h"
#include "GroupMover.h"

namespace infomap {

// Move the units of all levels to any other module on the level above, also in other branches of the
// hierarchy, as long as a sweep over the units gains more than this
void tuneUnits(GroupHierarchy& hierarchy, double minGainOfSweep, SearchState& state);

} // namespace infomap

#endif // GROUP_TUNING_H_
