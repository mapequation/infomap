/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef STACKCODELENGTH_H_
#define STACKCODELENGTH_H_

#include "../../core/IdVector.h"

namespace infomap {

class ColumnarStack;

// How the codelength of a stack is made up: what each module and the root is charged
struct StackBreakdown {
  double rootTerm = 0.0;
  IdVector<IdVector<double>> moduleTerm; // For each level. Empty for the leaf level.

  StackBreakdown() = default;
  // Zero for each module of the stack
  explicit StackBreakdown(const ColumnarStack& stack);

  double total() const;
};

// The codelength of a stack with at least one level of modules, from the flow of its levels. Work
// for a whole stack: the change for one unit is in ColumnarMapEquation.h.
//
// If `breakdown` is given it is made for the stack before, and the terms are added to it.

// With the standard map equation
double codelengthOf(const ColumnarStack& stack, StackBreakdown* breakdown = nullptr);
// The index codelength alone, with the standard map equation
double indexCodelengthOf(const ColumnarStack& stack);
// With the non-redundant map equation, in a network with this much flow to the outside
double nonRedundantCodelengthOf(const ColumnarStack& stack, double exitNetworkFlow, StackBreakdown* breakdown = nullptr);

} // namespace infomap

#endif // STACKCODELENGTH_H_
