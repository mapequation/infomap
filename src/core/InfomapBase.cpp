/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InfomapBase.h"
#include "../io/OutputPlan.h"

#include <map>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace infomap {

InfomapBase& InfomapBase::setInitialPartitionRows(const std::vector<unsigned int>& layerIds,
                                                  const std::vector<unsigned int>& nodeIds,
                                                  const std::vector<unsigned int>& moduleIds)
{
  if (nodeIds.size() != moduleIds.size())
    throw std::invalid_argument("setInitialPartition: node/module arrays must have equal length");
  m_initialPartition.layerIds = layerIds;
  m_initialPartition.nodeIds = nodeIds;
  m_initialPartition.moduleIds = moduleIds;
  return *this;
}

std::map<unsigned int, std::vector<unsigned int>> InfomapBase::getMultilevelModules(bool states)
{
  if (getConfig().haveMemory() && !states) {
    throw std::runtime_error("Cannot get multilevel modules on higher-order network without states.");
  }
  unsigned int maxDepth = maxTreeDepth();
  unsigned int numModuleLevels = maxDepth - 1;
  std::map<unsigned int, std::vector<unsigned int>> modules;
  if (maxDepth < 2) return modules;
  for (unsigned int level = 1; level <= numModuleLevels; ++level) {
    for (auto it(iterLeafNodes(static_cast<int>(level))); !it.isEnd(); ++it) {
      auto& node = *it;
      auto nodeId = states ? node.stateId : node.physicalId;
      modules[nodeId].push_back(it.moduleId());
    }
  }
  return modules;
}

void InfomapBase::writeResult(int trial)
{
  writeOutputArtifacts(*this, m_network, OutputPhase::AfterPartition, trial);
}

std::ostream& operator<<(std::ostream& out, const InfomapBase& infomap)
{
  return infomap.toString(out);
}

} // namespace infomap
