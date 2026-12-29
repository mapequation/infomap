/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LEAFPARTITION_H_
#define LEAFPARTITION_H_

#include "../../core/IdVector.h"

#include <limits>

namespace infomap {

// In bits. The columnar search takes a smaller gain for rounding.
constexpr double minImprovement = 1e-10;

// The leaf nodes in modules, with numbers from 0, and what the objective says of it
struct LeafPartition {
  IdVector<int> module;
  int numModules = 0;
  double codelength = std::numeric_limits<double>::infinity();

  bool isBetterThan(const LeafPartition& other) const { return codelength < other.codelength - minImprovement; }
};

} // namespace infomap

#endif // LEAFPARTITION_H_
