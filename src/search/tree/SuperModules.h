/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SUPER_MODULES_H_
#define SUPER_MODULES_H_

#include <vector>

namespace infomap {

class PartitionSearch;

// The modules of modules that a two-level search on the network of top modules finds
struct SuperModules {
  std::vector<unsigned int> superModules; // The super module of each top module
  std::vector<double> superModuleCodelengths; // The index codebook of each super module above its modules
  unsigned int numSuperModules = 0;
  double codelength = 0.0;
  double indexCodelength = 0.0;

  // Whether they are no level of their own: all modules in one, or each module alone
  bool isTrivial() const noexcept { return numSuperModules == 1 || numSuperModules == superModules.size(); }
};

// With onlyLinkedModules the search leaves out the modules without links to other
// modules, which end alone in it either way. Its codelengths then cover the searched
// modules only, so the result serves as merge candidates and not as a level of the tree.
// A tuneIterationLimit above 0 ends the search after one tune iteration less than that.
SuperModules searchSuperModules(PartitionSearch& search, bool onlyLinkedModules = false, unsigned int tuneIterationLimit = 0);

} // namespace infomap

#endif // SUPER_MODULES_H_
