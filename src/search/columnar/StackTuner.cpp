/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "StackTuner.h"
#include "ColumnarProblem.h"
#include "../BranchTuner.h"
#include "../../core/ColumnarStack.h"
#include "../../core/IdVector.h"

#include <algorithm>
#include <cstddef>
#include <random>
#include <utility>

namespace infomap {

namespace {

  class LeafLinks {
  public:
    explicit LeafLinks(const ColumnarLevel& leaves) : m_leaves(leaves) {}

    template <typename Function>
    void operator()(int leaf, const Function& function) const
    {
      for (const std::size_t link : rowPositions(m_leaves.outStart, leaf))
        function(m_leaves.outTarget[link], m_leaves.outFlow[link]);
      for (const std::size_t link : rowPositions(m_leaves.inStart, leaf))
        function(m_leaves.inTarget[link], m_leaves.inFlow[link]);
    }

  private:
    const ColumnarLevel& m_leaves;
  };

  using Tuner = BranchTuner<LeafLinks>;

  IdVector<Tuner::Level> levelsOf(const ColumnarStack& stack)
  {
    IdVector<Tuner::Level> levels(stack.numLevels());
    for (int k = 0; k <= stack.topLevel(); ++k) {
      const ColumnarLevel& units = stack.level(k);
      const IdVector<double>& use = k == 0 ? units.flow : units.enter;
      levels[k].units.reserve(units.n);
      for (int unit = 0; unit < units.n; ++unit)
        levels[k].units.emplace_back(units.exit[unit], units.enter[unit], use[unit]);
      if (k < stack.topLevel())
        levels[k].module = stack.assign(k);
    }
    return levels;
  }

} // namespace

bool canTuneBranches(const ColumnarProblem& problem)
{
  const auto& corrections = problem.corrections();
  return problem.flow().teleportKind() == TeleportKind::none
      && std::all_of(corrections.begin(), corrections.end(), [](const auto& c) { return c->participatesInMoveLoop() && c->readsLeafPartitionOnly(); });
}

bool tuneBranches(ColumnarStack& stack, const ColumnarProblem& problem, double minGainOfSweep)
{
  std::mt19937_64 random(problem.seed() + 1);
  BranchTunerOptions options;
  options.minGainOfSweep = minGainOfSweep;
  options.randomIndex = [&](std::size_t size) { return static_cast<std::size_t>(random() % size); };
  options.pollInterrupt = [&] { problem.pollInterrupt(); };
  Tuner tuner(levelsOf(stack), LeafLinks(problem.leaves()), std::move(options));

  IdVector<ColumnarCorrection*> corrections;
  for (const auto& correction : problem.corrections())
    corrections.push_back(correction.get());
  double gain = tuner.tuneLeaves(std::move(corrections));
  gain += tuner.tuneModules();
  if (gain <= 0.0)
    return false;
  for (int k = 0; k < stack.topLevel(); ++k)
    stack.setParents(k, tuner.levels()[k].module);
  stack.reaggregateFrom(0);
  return true;
}

} // namespace infomap
