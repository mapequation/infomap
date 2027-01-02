/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARMAPEQUATION_H_
#define COLUMNARMAPEQUATION_H_

#include "../../utils/infomath.h"

#include <limits>

namespace infomap {

// The map equation as the move loop of the columnar search needs it: what a module costs, and how
// the codelength changes if a unit moves. This is the innermost arithmetic of the search, so it is
// inline and keeps the logarithms that are asked for more than once.

// Taken off a lower bound for each bit that is added up in it, which is far more than the rounding
constexpr double boundRounding = 1e-13;

// The flow of a unit or a module, and the flow that enters and exits it
struct FlowRates {
  double flow = 0.0, enter = 0.0, exit = 0.0;
};

// The flow of a module and the terms of the codelength that it gives. A move changes them for two
// modules, while every unit with a link to a module reads them.
struct ModuleFlow : FlowRates {
  double enterLogEnter = 0.0, exitLogExit = 0.0, flowLogFlow = 0.0;

  ModuleFlow() = default;
  explicit ModuleFlow(const FlowRates& rates) : FlowRates(rates) { updateTerms(); }

  void updateTerms()
  {
    using infomath::plogp;
    enterLogEnter = plogp(enter);
    exitLogExit = plogp(exit);
    flowLogFlow = plogp(exit + flow);
  }

  double codelength() const { return flowLogFlow - enterLogEnter - exitLogExit; }
};

// The flow that enters any module, which is how often the index codebook is used
struct IndexFlow {
  double enter = 0.0, enterLogEnter = 0.0;

  IndexFlow() = default;
  explicit IndexFlow(double enter) : enter(enter), enterLogEnter(infomath::plogp(enter)) {}
};

// A module after a unit has left it or joined it, where `between` is the flow in both directions
// between the unit and the other units of the module
inline FlowRates ratesWithout(const FlowRates& module, const FlowRates& unit, double between)
{
  return { module.flow - unit.flow, module.enter - unit.enter + between, module.exit - unit.exit + between };
}

inline FlowRates ratesWith(const FlowRates& module, const FlowRates& unit, double between)
{
  return { module.flow + unit.flow, module.enter + unit.enter - between, module.exit + unit.exit - between };
}

// A unit that can move, and the part of the change that is the same wherever it goes
struct LeavingUnit {
  FlowRates unit;
  double between; // Flow in both directions between the unit and the rest of its module
  ModuleFlow module;
  double enterLogEnterAfter, exitLogExitAfter, flowLogFlowAfter; // Of the module without the unit

  LeavingUnit(const FlowRates& unit, const ModuleFlow& module, double between)
      : unit(unit),
        between(between),
        module(module),
        enterLogEnterAfter(infomath::plogp(module.enter - unit.enter + between)),
        exitLogExitAfter(infomath::plogp(module.exit - unit.exit + between)),
        flowLogFlowAfter(infomath::plogp(module.exit + module.flow - unit.exit - unit.flow + between)) {}

  // The change of the codelength of the module
  double moduleChange() const
  {
    return (module.enterLogEnter - enterLogEnterAfter) + (module.exitLogExit - exitLogExitAfter) - (module.flowLogFlow - flowLogFlowAfter);
  }
};

// The change of the codelength if the unit moves to `target`, where `between` is the flow in both
// directions between the two
inline double changeIfMoved(const IndexFlow& index, const LeavingUnit& leaving, const ModuleFlow& target, double between)
{
  using infomath::plogp;
  const FlowRates& unit = leaving.unit;
  const ModuleFlow& old = leaving.module;
  const double enter = plogp(index.enter + leaving.between - between) - index.enterLogEnter;
  const double enterLogEnter = -old.enterLogEnter - target.enterLogEnter
      + leaving.enterLogEnterAfter + plogp(target.enter + unit.enter - between);
  const double exitLogExit = -old.exitLogExit - target.exitLogExit
      + leaving.exitLogExitAfter + plogp(target.exit + unit.exit - between);
  const double flowLogFlow = -old.flowLogFlow - target.flowLogFlow
      + leaving.flowLogFlowAfter + plogp(target.exit + target.flow + unit.exit + unit.flow - between);
  return enter - enterLogEnter - exitLogExit + flowLogFlow;
}

// At most changeIfMoved(), except for rounding, and without a logarithm. `moduleChange` is
// that of the leaving unit.
inline double lowerBoundIfMoved(const IndexFlow& index, const LeavingUnit& leaving, double moduleChange, const ModuleFlow& target, double between)
{
  using infomath::plogpGrowthLowerBound;
  using infomath::plogpGrowthUpperBound;
  // The bounds divide by the flow, and do not hold if a move takes it below zero, which rounding can
  // do to a flow of about zero. So a module that has hardly any flow gets no bound.
  constexpr double smallestFlow = 1e-12;
  if (!(target.enter > smallestFlow && target.exit > smallestFlow && index.enter > smallestFlow))
    return -std::numeric_limits<double>::infinity();
  const double enterGrowth = leaving.unit.enter - between;
  const double exitGrowth = leaving.unit.exit - between;
  const double enterTerm = plogpGrowthUpperBound(target.enter, target.enterLogEnter, enterGrowth);
  const double exitTerm = target.enter == target.exit && enterGrowth == exitGrowth
      ? enterTerm
      : plogpGrowthUpperBound(target.exit, target.exitLogExit, exitGrowth);
  return moduleChange
      + plogpGrowthLowerBound(index.enter, index.enterLogEnter, leaving.between - between)
      - enterTerm - exitTerm
      + plogpGrowthLowerBound(target.exit + target.flow, target.flowLogFlow, exitGrowth + leaving.unit.flow);
}

} // namespace infomap

#endif // COLUMNARMAPEQUATION_H_
