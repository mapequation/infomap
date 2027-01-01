/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OUTPUT_MODULE_LINKS_H_
#define OUTPUT_MODULE_LINKS_H_

#include <map>
#include <string>
#include <vector>

namespace infomap {

struct PartitionResult;

// The flow between two children of a module, by their numbers in it, from 1
struct OutputModuleLink {
  unsigned int source;
  unsigned int target;
  double flow;
};
using OutputModuleLinks = std::vector<OutputModuleLink>; // Sorted, one for each pair
using OutputModuleLinksByPath = std::map<std::string, OutputModuleLinks>; // Of each module, such as 1:2

/**
 * The flow between the children of each module. A link of the network belongs to the lowest module
 * that holds both of its ends, as a link between the two children that they are in. With
 * `physicalLevel` the leaves of the tree are the physical nodes, each with its states in a module.
 */
OutputModuleLinksByPath aggregateModuleLinks(const PartitionResult& result, bool physicalLevel);

} // namespace infomap

#endif // OUTPUT_MODULE_LINKS_H_
