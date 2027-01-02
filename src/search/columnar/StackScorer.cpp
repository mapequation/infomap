/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "StackScorer.h"
#include "ColumnarProblem.h"
#include "../../objective/columnar/ColumnarCorrection.h"

#include <algorithm>
#include <functional>
#include <utility>

namespace infomap {

double StackScorer::score(const ColumnarStack& stack, StackBreakdown* breakdown) const
{
  if (breakdown != nullptr)
    *breakdown = StackBreakdown(stack);
  const double mapEquation = scoreWithoutCorrections(stack, breakdown);
  double corrections = 0.0;
  if (stack.numLevels() > 0)
    for (const auto& correction : m_problem.corrections())
      corrections += correction->termOf(stack, breakdown);
  return mapEquation + corrections;
}

double StackScorer::scoreWithoutCorrections(const ColumnarStack& stack, StackBreakdown* breakdown) const
{
  return m_isNonRedundant ? nonRedundantCodelengthOf(stack, m_problem.exitFlow(), breakdown) : codelengthOf(stack, breakdown);
}

double StackScorer::oneLevelCodelength() const
{
  ColumnarStack oneModule;
  oneModule.bind(m_problem.leaves(), m_problem.flow());
  oneModule.setFlat(IdVector<int>(m_problem.numLeaves(), 0), 1);
  return score(oneModule);
}

const StackScoreCache::Entry& StackScoreCache::entryOf(const ColumnarStack& stack)
{
  const std::size_t other = 1 - m_last;
  if (m_entries[m_last].version == stack.version())
    return m_entries[m_last];
  m_last = other;
  Entry& entry = m_entries[other];
  if (entry.version != stack.version()) {
    entry.breakdown = StackBreakdown(stack);
    const double mapEquation = m_scorer.scoreWithoutCorrections(stack, &entry.breakdown);
    entry.codelength = mapEquation + scoreCorrections(stack, entry.breakdown);
    entry.version = stack.version();
  }
  return entry;
}

double StackScoreCache::scoreCorrections(const ColumnarStack& stack, StackBreakdown& breakdown)
{
  const auto& corrections = m_scorer.problem().corrections();
  m_leafTerms.resize(corrections.size());
  double sum = 0.0;
  for (std::size_t i = 0; i < corrections.size(); ++i) {
    if (!corrections[i]->readsLeafPartitionOnly()) {
      sum += corrections[i]->termOf(stack, &breakdown);
      continue;
    }
    const LeafTerm& term = leafTermOf(*corrections[i], stack, m_leafTerms[i]);
    sum += term.total;
    IdVector<double>& moduleTerm = breakdown.moduleTerm[1];
    std::transform(term.moduleTerm.begin(), term.moduleTerm.end(), moduleTerm.begin(), moduleTerm.begin(), std::plus<double>());
    breakdown.rootTerm += term.rootTerm;
  }
  return sum;
}

// Brings `known` up to date with the lowest modules of the stack
const StackScoreCache::LeafTerm& StackScoreCache::leafTermOf(const ColumnarCorrection& correction, const ColumnarStack& stack, LeafTerm& known)
{
  if (known.leafPartitionVersion == stack.leafPartitionVersion())
    return known;
  StackBreakdown charges;
  charges.moduleTerm.resize(2);
  charges.moduleTerm[1].assign(stack.size(1), 0.0);
  known.total = correction.termOf(stack, &charges);
  known.rootTerm = charges.rootTerm;
  known.moduleTerm = std::move(charges.moduleTerm[1]);
  known.leafPartitionVersion = stack.leafPartitionVersion();
  return known;
}

} // namespace infomap
