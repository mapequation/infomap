/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef STACKSCORER_H_
#define STACKSCORER_H_

#include "../../core/columnar/ColumnarStack.h"
#include "../../core/IdVector.h"
#include "../../objective/columnar/StackCodelength.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace infomap {

class ColumnarCorrection;
class ColumnarProblem;

// The objective of a columnar search: the codelength of a stack with the corrections of the problem
class StackScorer {
public:
  // The non-redundant map equation takes the place of the standard one at all levels
  StackScorer(const ColumnarProblem& problem, bool isNonRedundant) : m_problem(problem), m_isNonRedundant(isNonRedundant) {}

  // If `breakdown` is given it gets what each module and the root is charged
  double score(const ColumnarStack& stack, StackBreakdown* breakdown = nullptr) const;
  // The map equation alone. Adds to the breakdown, which has been made for the stack.
  double scoreWithoutCorrections(const ColumnarStack& stack, StackBreakdown* breakdown) const;

  // Of all leaf nodes in one module
  double oneLevelCodelength() const;

  const ColumnarProblem& problem() const { return m_problem; }

private:
  const ColumnarProblem& m_problem;
  bool m_isNonRedundant;
};

/**
 * Remembers scores, for a search that asks for the same ones again. It has those of the last two
 * stacks, so that of the stack before an edit is there when the edit has been scored.
 *
 * Many corrections depend on the lowest modules alone. The terms of those are remembered too, as
 * most edits are made higher up.
 */
class StackScoreCache {
public:
  explicit StackScoreCache(const StackScorer& scorer) : m_scorer(scorer) {}

  double score(const ColumnarStack& stack) { return entryOf(stack).codelength; }
  // Valid until two other stacks have been scored
  const StackBreakdown& breakdownOf(const ColumnarStack& stack) { return entryOf(stack).breakdown; }

private:
  struct Entry {
    std::uint64_t version = 0; // Of the stack. No stack has version 0.
    double codelength = 0.0;
    StackBreakdown breakdown;
  };
  struct LeafTerm {
    std::uint64_t leafPartitionVersion = 0;
    double total = 0.0;
    double rootTerm = 0.0;
    IdVector<double> moduleTerm; // Of the lowest modules
  };

  const Entry& entryOf(const ColumnarStack& stack);
  double scoreCorrections(const ColumnarStack& stack, StackBreakdown& breakdown);
  static const LeafTerm& leafTermOf(const ColumnarCorrection& correction, const ColumnarStack& stack, LeafTerm& known);

  const StackScorer& m_scorer;
  std::array<Entry, 2> m_entries;
  std::size_t m_last = 0; // The entry that was asked for last
  IdVector<LeafTerm> m_leafTerms; // For each correction
};

} // namespace infomap

#endif // STACKSCORER_H_
