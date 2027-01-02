/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARMOVELOOP_H_
#define COLUMNARMOVELOOP_H_

#include "ModulePartition.h"
#include "../../core/columnar/ColumnarLevel.h"
#include "../../core/IdVector.h"
#include "../../objective/columnar/ColumnarCorrection.h"
#include "../../objective/columnar/MoveCandidates.h"

namespace infomap {

class ColumnarProblem;

struct MoveLoopOptions {
  unsigned int maxSweeps = 10;
  // Whether a unit can leave for a module of its own. Without it the units are only sorted between
  // the modules there are.
  bool usesEmptyModules = true;
  // Whether the corrections are asked for modules to consider. Only if the units are leaf nodes.
  bool asksCorrections = false;
};

/**
 * Moves units one at a time to the module that makes the codelength shortest, in sweeps over all
 * units in random order. A unit is looked at again only if it or a neighbour has moved. The sweeps
 * end when one gives no improvement.
 *
 * Run with several threads, a sweep looks at a number of units side by side and then makes their
 * moves one by one. If a neighbour has moved, or the move does not pay any longer, the unit is
 * looked at again.
 */
class ColumnarMoveLoop {
public:
  /**
   * Improve the partition of these units.
   * @param corrections those that take part, which know what the units are
   * @return the sum of the corrections for the partition
   */
  double run(ModulePartition& partition, const ColumnarLevel& units, const IdVector<ColumnarCorrection*>& corrections, const ColumnarProblem& problem, const MoveLoopOptions& options);

  // What a thread writes when it looks at the moves of a unit
  struct Scratch {
    MoveCandidates candidates;
    IdVector<double> deltas; // The change of the codelength for each candidate, or a lower bound
    IdVector<double> correctionDeltas; // For each correction a row with the change for each candidate
    IdVector<int> proposed; // Modules from the corrections
    IdVector<ColumnarCorrection::VisitCache> visits; // For each correction
  };

private:
  IdVector<Scratch> m_scratch; // One for each thread, kept between the runs
};

} // namespace infomap

#endif // COLUMNARMOVELOOP_H_
