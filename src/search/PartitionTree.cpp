/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionTree.h"
#include "SearchLog.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <numeric>
#include <vector>

namespace infomap {

void PartitionTree::scoreLeafNodes()
{
  useIndexCodelengthOfObjective();
  initObjectiveForNetwork();

  // The codelength of the partition with one module, and not of the root alone, since
  // --preferred-number-of-modules adds a term for the number of modules
  m_oneLevelCodelength = calcCodelength(root()) + calcTreeCodelengthCost(1);
  Console::detail(1, "one-level codelength: {}", logText(m_oneLevelCodelength));
}

void PartitionTree::initObjectiveForNetwork()
{
  objective().initNetwork(root());
  if (!isWholeNetwork())
    objective().initSubNetwork(root());
  m_objectiveTermsAreForLeafNetwork = root().firstChild() != nullptr && root().firstChild()->isLeaf();
}

unsigned int PartitionTree::depthOfFirstLeaf() const noexcept
{
  return root().firstDepthBelow();
}

unsigned int PartitionTree::countTopModulesOfManyNodes() const
{
  return static_cast<unsigned int>(std::count_if(root().begin(), root().end(), [](const InfoNode& module) { return module.childDegree() > 1; }));
}

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
std::vector<unsigned int> PartitionTree::noiseTopModules() const
{
  std::vector<unsigned int> noise;
  unsigned int index = 1;
  for (const InfoNode& module : root()) {
    if (objective().isNoiseModule(module))
      noise.push_back(index);
    ++index;
  }
  return noise;
}
#endif

double PartitionTree::calcCodelengthOnTree(InfoNode& root, bool includeRoot) const
{
  double totalCodelength = 0.0;
  for (InfoNode& module : root.modules()) {
    if (!includeRoot && module.isRoot())
      continue;
    module.codelength = calcCodelength(module);
    totalCodelength += module.codelength;
  }
  // Added to the total only, never written into a node's codelength: the term
  // belongs to the partition, and the two callers that pass includeRoot=false do
  // so for the per-node side effect and discard this return value.
  return totalCodelength + calcTreeCodelengthCost(root.childDegree());
}

void PartitionTree::useVirtualModuleEdges(const std::vector<InfoNode*>& nodes, const std::vector<InfoNode*>& modules, const VirtualModuleEdges::Degrees& degrees)
{
  if (m_ownModuleEdges == nullptr)
    m_ownModuleEdges = std::make_unique<VirtualModuleEdges>(*m_virtualLeafEdges);
  m_ownModuleEdges->addLevel(nodes, modules, degrees);
  m_moduleEdges = m_ownModuleEdges.get();
}

void PartitionTree::storeModuleEdges()
{
  if (m_ownModuleEdges != nullptr)
    m_ownModuleEdges->store();
  dropVirtualModuleEdges();
}

unsigned int PartitionTree::removeModules()
{
  const unsigned int numLevels = m_tree.removeModules();
  if (numLevels > 0)
    Console::detail(2, "removed {} levels of modules", numLevels);
  return numLevels;
}

unsigned int PartitionTree::removeSubModules()
{
  const unsigned int numLevels = m_tree.removeSubModules();
  if (numLevels > 0)
    Console::detail(2, "removed {} levels of sub-modules", numLevels);
  return numLevels;
}

void PartitionTree::putAllNodesInOneModule(double codelength)
{
  InfoNode& module = root().replaceChildrenWithOneNode();
  // That removes one level. The leaf nodes can be further down, and at different depths.
  while (std::any_of(module.begin(), module.end(), [](const InfoNode& node) { return !node.isLeaf(); }))
    module.replaceChildrenWithGrandChildren();
  module.data = root().data;
  module.copyObjectiveData(root());
  module.index = 0;
  for (InfoNode& node : module)
    node.index = 0;
  // With one module there is no index codebook to pay for
  module.codelength = codelength;
  root().codelength = 0.0;
  setHierarchicalCodelength(codelength);
  updateNumNonTrivialTopModules();
}

void PartitionTree::useModulesAsLeafNodes()
{
  m_tree.collapseTopModules();
  const unsigned int numLinks = std::accumulate(leafNodes().begin(), leafNodes().end(), 0U, [](unsigned int sum, const InfoNode* module) { return sum + module->outDegree(); });
  Console::detail(1, "hard-partitioned the network to {} nodes and {} links with codelength {}", numLeafNodes(), numLinks, text::stringify(objective()));
}

void PartitionTree::restoreHardPartition()
{
  const unsigned int numModules = numLeafNodes();
  const unsigned int numNodes = m_tree.expandCollapsedModules();
  Console::detail(1, "expanded {} hard modules to {} original nodes", numModules, numNodes);
}

} // namespace infomap
