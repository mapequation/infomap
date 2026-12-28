/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARINPUT_H_
#define COLUMNARINPUT_H_

#include "ColumnarProblem.h"
#include "../core/ColumnarLevel.h"

#include <memory>

namespace infomap {

class PartitionSearch;

// What the columnar searches of a run read of the network. It is made once, and all trials
// borrow it, also those that run in parallel: the leaf level is the largest allocation of a run.
struct ColumnarInput {
  std::shared_ptr<const ColumnarLevel> leaves; // The tree of each search reads its edges from it too
  double totalDegree = 0.0; // The divisor of the entropy bias correction
};

/**
 * The problem of a PartitionSearch: its leaf nodes, with the flow model and the corrections that its
 * configuration asks for. Both `search` and `input` must outlive it.
 */
ColumnarProblem makeColumnarProblem(PartitionSearch& search, const ColumnarInput& input, unsigned long seed);

} // namespace infomap

#endif // COLUMNARINPUT_H_
