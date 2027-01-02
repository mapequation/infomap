/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARPROBLEM_H_
#define COLUMNARPROBLEM_H_

#include "../../core/columnar/ColumnarBoundaryFlow.h"
#include "../../core/columnar/ColumnarLevel.h"
#include "../../core/IdVector.h"
#include "../../objective/columnar/ColumnarCorrection.h"

#include <functional>
#include <memory>
#include <utility>

namespace infomap {

// What a search gets from the run that it is a part of
struct ColumnarRunContext {
  std::function<void()> pollInterrupt; // Throws if the run is to stop
  // Whether several threads look at moves side by side (--inner-parallelization). The result is the
  // same for any number of threads, but not the same as without this.
  bool pricesAhead = false;
  std::function<void(unsigned int)> recordTeamSize; // Called with the number of threads
};

/**
 * What a columnar search is about: the leaf nodes with their links, the flow model, the corrections
 * that are added to the map equation, and the seed.
 *
 * A hierarchical search makes many small searches, in a part of the network or of modules instead of
 * nodes. Each of those has a problem of its own, made with part().
 */
class ColumnarProblem {
public:
  ColumnarProblem(ColumnarLevel leaves, const ColumnarBoundaryFlow& flow, unsigned long seed, ColumnarRunContext run = {});
  // The leaf level is lent, and must stay as it is as long as this is in use
  static ColumnarProblem withBorrowedLeaves(const ColumnarLevel& leaves, const ColumnarBoundaryFlow& flow, unsigned long seed, ColumnarRunContext run = {});

  // For a search among these units, without corrections. The exit flow is what leaves them all for
  // the rest of the network. It is coded in their index codebook.
  ColumnarProblem part(ColumnarLevel units, double exitFlow) const;
  // For a search among all modules of a level, for modules of them
  ColumnarProblem ofModules(ColumnarLevel modules) const;

  const ColumnarLevel& leaves() const { return *m_leaves; }
  int numLeaves() const { return m_leaves->n; }
  // The number of leaf nodes in the problem that this is a part of, or a part of a part
  int numLeavesOfWhole() const { return m_numLeavesOfWhole; }
  const ColumnarBoundaryFlow& flow() const { return m_flow; }
  double exitFlow() const { return m_exitFlow; }
  double leafFlowLogFlow() const { return m_leafFlowLogFlow; } // The sum over the leaf nodes
  unsigned long seed() const { return m_seed; }
  const ColumnarRunContext& run() const { return m_run; }
  void pollInterrupt() const
  {
    if (m_run.pollInterrupt)
      m_run.pollInterrupt();
  }

  // Corrections. A search keeps what it knows of its modules in them.

  void addCorrection(std::unique_ptr<ColumnarCorrection> correction) { m_corrections.push_back(std::move(correction)); }
  const IdVector<std::unique_ptr<ColumnarCorrection>>& corrections() const { return m_corrections; }
  // Add those of `whole` that shape modules of nodes, for these leaf nodes of it
  void addCorrectionsForLeaves(const ColumnarProblem& whole, const IdVector<int>& leaves);
  // Add those of `whole` that depend on the top modules, for a search of modules to have there
  void addCorrectionsForTopModules(const ColumnarProblem& whole);

  // Whether a correction looks at an attribute of the nodes, which can make many of them belong
  // together that have no reason to if they are taken one by one
  bool hasAttributeCorrections() const;
  // Whether a correction has modules to propose besides those that a leaf node has links to
  bool hasProposingCorrections() const;
  // The number of top modules to steer to, or 0
  int targetTopModules() const;

private:
  ColumnarProblem(std::unique_ptr<const ColumnarLevel> owned, const ColumnarLevel& leaves, const ColumnarBoundaryFlow& flow, unsigned long seed, ColumnarRunContext run);

  std::unique_ptr<const ColumnarLevel> m_ownedLeaves; // Null if they are lent
  const ColumnarLevel* m_leaves;
  ColumnarBoundaryFlow m_flow;
  unsigned long m_seed;
  ColumnarRunContext m_run;
  int m_numLeavesOfWhole;
  double m_exitFlow = 0.0;
  double m_leafFlowLogFlow = 0.0;
  IdVector<std::unique_ptr<ColumnarCorrection>> m_corrections;
};

} // namespace infomap

#endif // COLUMNARPROBLEM_H_
