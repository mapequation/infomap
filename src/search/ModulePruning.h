/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MODULE_PRUNING_H_
#define MODULE_PRUNING_H_

namespace infomap {

class PartitionSearch;

/**
 * Dissolve every intermediate module whose index codebook no longer pays for
 * itself: its children move into its parent, one level up. Best-first over the
 * whole tree; each gain is priced through the objective on the spliced tree.
 * @return the number of modules dissolved
 */
unsigned int dissolveUnprofitableModules(PartitionSearch& search);

/**
 * Flatten every module whose sub-tree codes worse than the module as a leaf
 * module of all the leaves under it. Bottom-up, so a module is judged on what is
 * left below it. Only -F on a seeded tree needs it: there the search keeps levels
 * from the seed that no accept test has compared with the module flat.
 * @return the number of modules flattened
 */
unsigned int flattenUnprofitableModules(PartitionSearch& search);

} // namespace infomap

#endif // MODULE_PRUNING_H_
