/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LEVELDISSOLUTION_H_
#define LEVELDISSOLUTION_H_

#include "../../core/IdVector.h"
#include "../../objective/columnar/StackCodelength.h"

#include <queue>

namespace infomap {

class ColumnarProblem;
class ColumnarStack;

/**
 * Dissolves the modules of modules whose index codebook does not pay for itself: their children
 * become children of their parent. The one that gains most is dissolved first.
 *
 * The leaf nodes are then no longer on the same level, so the result does not fit in a stack. It is
 * given as a tree of nodes instead, where the root is node 0 and each module of the stack has a
 * number from nodeOf().
 *
 * No leaf node changes its lowest module, and the corrections depend on those and on the number of
 * codebooks, so the gain is exact. It is so with the standard map equation only.
 */
class LevelDissolution {
public:
  LevelDissolution(const ColumnarStack& stack, const ColumnarProblem& problem);

  // Dissolve what pays, and return how much shorter the codelength gets
  double run();

  bool isAnyDissolved() const { return !m_dissolved.empty(); }
  int numNodes() const { return static_cast<int>(m_parent.size()); }
  int nodeOf(int level, int module) const { return m_firstOfLevel[level] + module; }
  int parentOf(int node) const { return m_parent[node]; }
  // In the order they were dissolved, each into the parent that it had then
  const IdVector<int>& dissolvedNodes() const { return m_dissolved; }

  // What each node is charged after run(), given the stack and what its modules were charged. NaN for
  // those that are dissolved.
  IdVector<double> codelengthOfNodes(const ColumnarStack& stack, const StackBreakdown& before) const;

private:
  struct Candidate {
    double gain;
    unsigned int version; // Out of date if another one has been made for the node since
    int node;
    // On a tie the first node comes first, for the same result each time
    bool operator<(const Candidate& other) const noexcept { return gain < other.gain || (gain == other.gain && node > other.node); }
  };

  void offer(int node);
  double gainOf(int node) const;
  void dissolve(int node);
  double indexCodelength(int node) const;
  double correctionOf(int node) const;
  bool hasExitCodeword(int node) const;

  const ColumnarProblem& m_problem;
  double m_correctionGain = 0.0; // For each codebook less
  int m_endOfCandidates; // The nodes from here on are to stay

  IdVector<int> m_firstOfLevel; // The first node of each level
  IdVector<int> m_parent;
  IdVector<double> m_enter, m_exit;
  // A child that is dissolved stays in the list, as the root can have very many children to look
  // through. So they are counted.
  IdVector<IdVector<int>> m_children;
  IdVector<int> m_numChildren;
  IdVector<char> m_isDissolved;
  // Over the children, for a gain without a look at each of them
  IdVector<double> m_sumEnter, m_sumEnterLogEnter;

  std::priority_queue<Candidate> m_queue;
  IdVector<unsigned int> m_version;
  IdVector<int> m_dissolved;
};

} // namespace infomap

#endif // LEVELDISSOLUTION_H_
