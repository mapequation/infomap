/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PARTIALSEED_H_
#define PARTIALSEED_H_

#include "../../core/columnar/ColumnarLevel.h"
#include "../../core/IdVector.h"

namespace infomap {

/**
 * Where to start a new search from a partition that has been searched before.
 *
 * From units on their own the search would lose what was found, and from the partition as it is it
 * would end where it started. So the units that are held most tightly by the links in their modules
 * stay, and the others get a module each, to be placed again.
 * @param units with only the links between them
 * @param module of each unit, with any numbers
 * @return the module of each unit to start with, with numbers from 0
 */
IdVector<int> partialSeed(const ColumnarLevel& units, const IdVector<int>& module);

} // namespace infomap

#endif // PARTIALSEED_H_
