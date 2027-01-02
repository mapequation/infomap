/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "LossyCorrection.h"
#include "StackCodelength.h"
#include "../OptionalTerms.h"
#include "../../core/columnar/ColumnarStack.h"
#include "../../utils/infomath.h"

#include <cassert>
#include <cstddef>
#include <utility>

namespace infomap {

LossyCorrection::LossyCorrection(IdVector<double> leafFlow, IdVector<double> leafEntropy, double lambda)
    : m_leaves(leafFlow.size()), m_lambda(lambda)
{
  assert(leafEntropy.size() == leafFlow.size());
  for (std::size_t leaf = 0; leaf < leafFlow.size(); ++leaf)
    m_leaves[leaf] = { leafFlow[leaf], infomath::plogp(leafFlow[leaf]), leafEntropy[leaf] };
}

double LossyCorrection::gain(const Naming& module) const
{
  return noiseModuleGain(infomath::plogp(module.flow), module.flowLogFlow, module.entropy, m_lambda);
}

IdVector<LossyCorrection::Naming> LossyCorrection::modulesOf(const IdVector<int>& leafModule, int numModules) const
{
  IdVector<Naming> modules(numModules);
  for (std::size_t leaf = 0; leaf < leafModule.size(); ++leaf)
    modules[leafModule[leaf]] = modules[leafModule[leaf]] + m_leaves[leaf];
  return modules;
}

double LossyCorrection::termOf(const ColumnarStack& stack, StackBreakdown* breakdown) const
{
  if (!stack.hasModules())
    return 0.0;
  const IdVector<Naming> modules = modulesOf(stack.assign(0), stack.size(1));
  double sum = 0.0;
  for (int module = 0; module < stack.size(1); ++module) {
    const double moduleGain = gain(modules[module]);
    sum += moduleGain;
    if (breakdown != nullptr)
      breakdown->moduleTerm[1][module] -= moduleGain;
  }
  return -sum;
}

double LossyCorrection::initMoveLoop(const IdVector<int>& leafModule, int numModules)
{
  m_modules = modulesOf(leafModule, numModules);
  double sum = 0.0;
  for (const Naming& module : m_modules)
    sum += gain(module);
  return -sum;
}

double LossyCorrection::moveDelta(int leaf, int oldModule, int newModule, VisitCache& /*visit*/) const
{
  if (oldModule == newModule)
    return 0.0;
  const Naming &from = m_modules[oldModule], &to = m_modules[newModule];
  const double oldGrowth = gain(from - m_leaves[leaf]) - gain(from);
  const double newGrowth = gain(to + m_leaves[leaf]) - gain(to);
  return -(oldGrowth + newGrowth);
}

void LossyCorrection::applyMove(int leaf, int oldModule, int newModule)
{
  if (oldModule == newModule)
    return;
  m_modules[oldModule] = m_modules[oldModule] - m_leaves[leaf];
  m_modules[newModule] = m_modules[newModule] + m_leaves[leaf];
}

double LossyCorrection::mergeDelta(int from, int into) const
{
  const Naming &a = m_modules[from], &b = m_modules[into];
  return -(gain(a + b) - gain(a) - gain(b));
}

void LossyCorrection::applyMerge(int from, int into)
{
  m_modules[into] = m_modules[into] + m_modules[from];
  m_modules[from] = {};
}

std::unique_ptr<ColumnarCorrection> LossyCorrection::sliceForLeaves(const IdVector<int>& leaves) const
{
  IdVector<double> flow, entropy;
  flow.reserve(leaves.size());
  entropy.reserve(leaves.size());
  for (const int leaf : leaves) {
    flow.push_back(m_leaves[leaf].flow);
    entropy.push_back(m_leaves[leaf].entropy);
  }
  return std::make_unique<LossyCorrection>(std::move(flow), std::move(entropy), m_lambda);
}

} // namespace infomap
