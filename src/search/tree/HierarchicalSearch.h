/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef HIERARCHICAL_SEARCH_H_
#define HIERARCHICAL_SEARCH_H_

namespace infomap {

class PartitionSearch;

// Find the modules of a two-level tree, then modules of those and modules within them. A tree of
// more than two levels to start from is refined instead.
void hierarchicalPartition(PartitionSearch& search);

} // namespace infomap

#endif // HIERARCHICAL_SEARCH_H_
