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
#include <utility>
#include <vector>

namespace infomap {

struct PartitionResult;

using OutputModuleLink = std::pair<unsigned int, unsigned int>; // The numbers of two children of a module, from 1
using OutputModuleLinkFlow = std::pair<OutputModuleLink, double>;
using OutputModuleLinkFlows = std::vector<OutputModuleLinkFlow>; // Sorted, one for each pair
using OutputModuleLinks = std::map<std::string, OutputModuleLinkFlows>; // By the path of the module, such as 1:2

/**
 * The flow between the children of each module. A link of the network belongs to the lowest module
 * that holds both of its ends, as a link between the two children that they are in. With
 * `physicalLevel` the leaves of the tree are the physical nodes, each with its states in a module.
 */
OutputModuleLinks aggregateModuleLinks(const PartitionResult& result, bool physicalLevel);

} // namespace infomap

#endif // OUTPUT_MODULE_LINKS_H_
