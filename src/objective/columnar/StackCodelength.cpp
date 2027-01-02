/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "StackCodelength.h"
#include "NonRedundantTerms.h"
#include "../../core/columnar/ColumnarLevel.h"
#include "../../core/columnar/ColumnarStack.h"
#include "../../utils/infomath.h"

#include <algorithm>
#include <functional>
#include <numeric>

namespace infomap {

using infomath::plogp;

namespace {

  constexpr double smallestFlow = 1e-16; // A module whose codebook is used less than this is not charged for it

  // Adds up a codelength, and the same terms for each module if there is a breakdown
  class CodelengthSum {
  public:
    explicit CodelengthSum(StackBreakdown* breakdown) : m_breakdown(breakdown) {}

    void addModule(int level, int module, double term)
    {
      m_total += term;
      if (m_breakdown != nullptr)
        m_breakdown->moduleTerm[level][module] += term;
    }

    void addRoot(double term)
    {
      m_total += term;
      if (m_breakdown != nullptr)
        m_breakdown->rootTerm += term;
    }

    double total() const { return m_total; }

  private:
    double m_total = 0.0;
    StackBreakdown* m_breakdown;
  };

  void addLeafModules(CodelengthSum& sum, const ColumnarStack& stack)
  {
    const ColumnarLevel &leaves = stack.level(0), &modules = stack.level(1);
    IdVector<double> use(modules.n); // How often each codebook is used
    std::transform(modules.flow.begin(), modules.flow.end(), modules.exit.begin(), use.begin(), std::plus<double>());
    IdVector<double> entropy(modules.n, 0.0);
    for (int leaf = 0; leaf < leaves.n; ++leaf) {
      const int module = stack.leafModule(leaf);
      if (use[module] >= smallestFlow)
        entropy[module] -= plogp(leaves.flow[leaf] / use[module]);
    }
    for (int module = 0; module < modules.n; ++module) {
      if (use[module] < smallestFlow)
        continue;
      entropy[module] -= plogp(modules.exit[module] / use[module]);
      sum.addModule(1, module, entropy[module] * use[module]);
    }
  }

  // The modules in level k, which have the modules in level k - 1 as children
  void addModulesOfModules(CodelengthSum& sum, const ColumnarStack& stack, int k)
  {
    const ColumnarLevel &children = stack.level(k - 1), &modules = stack.level(k);
    IdVector<double> enter(modules.n, 0.0), enterLogEnter(modules.n, 0.0); // Of the children
    for (int child = 0; child < children.n; ++child) {
      const int module = stack.parent(k - 1, child);
      enter[module] += children.enter[child];
      enterLogEnter[module] += plogp(children.enter[child]);
    }
    for (int module = 0; module < modules.n; ++module) {
      const double exit = modules.exit[module];
      const double use = exit + enter[module]; // Can be more than the flow of the module, as feature nodes are not coded
      if (use < smallestFlow)
        continue;
      sum.addModule(k, module, plogp(use) - enterLogEnter[module] - plogp(exit));
    }
  }

  void addNonRedundantLeafModules(CodelengthSum& sum, const ColumnarStack& stack)
  {
    const ColumnarLevel &leaves = stack.level(0), &modules = stack.level(1);
    IdVector<double> leafFlowLogFlow(modules.n, 0.0);
    for (int leaf = 0; leaf < leaves.n; ++leaf)
      leafFlowLogFlow[stack.leafModule(leaf)] += plogp(leaves.flow[leaf]);
    for (int module = 0; module < modules.n; ++module)
      sum.addModule(1, module, nonRedundantLeafModule(modules.flow[module], modules.enter[module], modules.exit[module], leafFlowLogFlow[module]));
  }

  void addNonRedundantModulesOfModules(CodelengthSum& sum, const ColumnarStack& stack, int k)
  {
    const ColumnarLevel &children = stack.level(k - 1), &modules = stack.level(k);
    IdVector<double> enterOfChildren(modules.n, 0.0);
    for (int child = 0; child < children.n; ++child)
      enterOfChildren[stack.parent(k - 1, child)] += children.enter[child];
    for (int child = 0; child < children.n; ++child) {
      const int module = stack.parent(k - 1, child);
      sum.addModule(k, module, nonRedundantChild(children.enter[child], children.exit[child], modules.exit[module] + enterOfChildren[module]));
    }
    for (int module = 0; module < modules.n; ++module)
      sum.addModule(k, module, nonRedundantModule(modules.enter[module], modules.exit[module], enterOfChildren[module]));
  }

  // The root is a module of modules, with the flow between the network and the outside
  void addNonRedundantRoot(CodelengthSum& sum, const ColumnarLevel& topModules, double exitNetworkFlow)
  {
    const double enterOfChildren = std::accumulate(topModules.enter.begin(), topModules.enter.end(), 0.0);
    for (int module = 0; module < topModules.n; ++module)
      sum.addRoot(nonRedundantChild(topModules.enter[module], topModules.exit[module], exitNetworkFlow + enterOfChildren));
    sum.addRoot(nonRedundantModule(exitNetworkFlow, exitNetworkFlow, enterOfChildren));
  }

} // namespace

StackBreakdown::StackBreakdown(const ColumnarStack& stack) : moduleTerm(stack.numLevels())
{
  for (int k = 1; k < stack.numLevels(); ++k)
    moduleTerm[k].assign(stack.size(k), 0.0);
}

double StackBreakdown::total() const
{
  return std::accumulate(moduleTerm.begin(), moduleTerm.end(), rootTerm, [](double sum, const IdVector<double>& terms) {
    return std::accumulate(terms.begin(), terms.end(), sum);
  });
}

double indexCodelengthOf(const ColumnarStack& stack)
{
  double enter = 0.0, enterLogEnter = 0.0; // Of the top modules
  for (const double enterOfModule : stack.level(stack.topLevel()).enter) {
    enter += enterOfModule;
    enterLogEnter += plogp(enterOfModule);
  }
  return plogp(enter) - enterLogEnter;
}

double codelengthOf(const ColumnarStack& stack, StackBreakdown* breakdown)
{
  CodelengthSum sum(breakdown);
  addLeafModules(sum, stack);
  for (int k = 2; k <= stack.topLevel(); ++k)
    addModulesOfModules(sum, stack, k);
  sum.addRoot(indexCodelengthOf(stack));
  return sum.total();
}

double nonRedundantCodelengthOf(const ColumnarStack& stack, double exitNetworkFlow, StackBreakdown* breakdown)
{
  CodelengthSum sum(breakdown);
  addNonRedundantLeafModules(sum, stack);
  for (int k = 2; k <= stack.topLevel(); ++k)
    addNonRedundantModulesOfModules(sum, stack, k);
  addNonRedundantRoot(sum, stack.level(stack.topLevel()), exitNetworkFlow);
  return sum.total();
}

} // namespace infomap
