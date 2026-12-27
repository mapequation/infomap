/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RECURSIVE_SEARCH_H_
#define RECURSIVE_SEARCH_H_

namespace infomap {

class PartitionSearch;

// Look for modules within each module, and within those, on as many levels as shorten the code
void recursivePartition(PartitionSearch& search);

} // namespace infomap

#endif // RECURSIVE_SEARCH_H_
