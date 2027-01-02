/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef NONREDUNDANTTERMS_H_
#define NONREDUNDANTTERMS_H_

#include "../../utils/infomath.h"

#include <cmath>

namespace infomap {

/**
 * The terms of the non-redundant map equation, which is what the walk costs with a code that names
 * nothing the receiver already knows. The code differs from the standard one in two ways:
 *  - The index codebook that is used after a walker leaves a module does not have that module.
 *  - A codebook that is used after a walker enters has no codeword for exit.
 *
 * A cost depends on the flow between two particular modules only through terms that cancel, so a
 * module needs no more than its own enter and exit flow and those of its children. The entropy of
 * the leaf nodes is the same for every partition, and is put on the modules that have them.
 */

// Flow below this is none
constexpr double smallestNonRedundantFlow = 1e-16;

/**
 * A module of leaf nodes, with the sum of plogp of their flow.
 *
 * Its codebook is used for each step from a node in the module, which is flow - enter + exit times.
 * That differs from the flow of the module if there are steps that no link has, as teleportation
 * that is not recorded.
 */
inline double nonRedundantLeafModule(double flow, double enter, double exit, double leafFlowLogFlow)
{
  using infomath::log2;
  using infomath::plogp;
  double term = -leafFlowLogFlow;
  if (flow + exit < smallestNonRedundantFlow)
    return term;
  term += (flow - enter + exit) * log2(flow + exit) - plogp(exit);
  if (flow > smallestNonRedundantFlow)
    term += enter * log2(flow);
  return term;
}

// What a child adds to the index codebook of its parent, where `indexFlow` is the exit flow of the
// parent and the enter flow of all its children
inline double nonRedundantChild(double enter, double exit, double indexFlow)
{
  using infomath::log2;
  using infomath::plogp;
  double term = -plogp(enter);
  if (indexFlow - enter > smallestNonRedundantFlow)
    term += exit * log2(indexFlow - enter);
  return term;
}

// What a module of modules adds itself: to exit, and to choose a child when the walker enters
inline double nonRedundantModule(double enter, double exit, double enterOfChildren)
{
  using infomath::log2;
  using infomath::plogp;
  double term = -plogp(exit);
  if (enterOfChildren > smallestNonRedundantFlow)
    term += enter * log2(enterOfChildren);
  return term;
}

} // namespace infomap

#endif // NONREDUNDANTTERMS_H_
