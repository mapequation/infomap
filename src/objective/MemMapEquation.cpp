/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "MemMapEquation.h"
#include "../core/FlowData.h"
#include "../core/InfoNode.h"
#include "../utils/Log.h"
#include "../utils/format.h"

#include <vector>
#include <map>
#include <utility>
#include <algorithm>
#include <numeric>
#include <unordered_map>

namespace infomap {

// ===================================================
// Init
// ===================================================

void MemMapEquation::init(const Config& config)
{
  Base::init(config);
  m_onlyLeafModulesHavePhysicalNodes = config.columnarSearch;
}

void MemMapEquation::initNetwork(InfoNode& root)
{
  initPhysicalNodes(root);
}

void MemMapEquation::initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  initPartitionOfPhysicalNodes(nodes);
  calculateNodeFlow_log_nodeFlow();
  Base::initPartition(nodes, moduleFlowData);
}

void MemMapEquation::initPartitionFromModules(std::vector<InfoNode*>& nodes, const std::vector<ModuleFlowData>& moduleFlowData, unsigned int numModules)
{
  initPartitionOfPhysicalNodes(nodes);
  calculateNodeFlow_log_nodeFlow();
  Base::initPartitionFromModules(nodes, moduleFlowData, numModules);
}

namespace {

  // Numbers the physical nodes of a network from zero, by ascending id
  class PhysicalNodeIndices {
  public:
    explicit PhysicalNodeIndices(std::vector<unsigned int> ids) : m_ids(std::move(ids))
    {
      std::sort(m_ids.begin(), m_ids.end());
      m_ids.erase(std::unique(m_ids.begin(), m_ids.end()), m_ids.end());
      m_areConsecutive = m_ids.empty() || m_ids.back() - m_ids.front() + 1 == m_ids.size();
    }

    unsigned int size() const { return static_cast<unsigned int>(m_ids.size()); }

    // Whether each id is its own index
    bool areTheIds() const { return m_ids.empty() || (m_areConsecutive && m_ids.front() == 0); }

    unsigned int operator[](unsigned int id) const
    {
      return m_areConsecutive ? id - m_ids.front() : static_cast<unsigned int>(std::lower_bound(m_ids.begin(), m_ids.end(), id) - m_ids.begin());
    }

  private:
    std::vector<unsigned int> m_ids;
    bool m_areConsecutive = true;
  };

  // The entry of the module that a node is in, which each of its physical nodes must have
  std::vector<ModuleMemNodes>::iterator findOldModule(std::vector<ModuleMemNodes>& moduleToMemNodes, unsigned int module, unsigned int physNodeIndex)
  {
    const auto it = findModuleMemNodes(moduleToMemNodes, module);
    if (it == moduleToMemNodes.end() || it->module != module)
      throw std::length_error(fmt::format(FMT_STRING("Couldn't find old module {} in physical node {}"), module, physNodeIndex));
    return it;
  }

} // namespace

// The root has the flow of each physical node, for the codelength without modules
void MemMapEquation::addPhysicalNodesOfRoot(InfoNode& root)
{
  std::unordered_map<unsigned int, double> flowByPhysicalId;
  for (const InfoNode& node : root.leafNodes()) {
    if (node.physicalNodes().empty())
      flowByPhysicalId[tree().leafIds().physicalId(node.number)] += node.data.flow;
    // Those of a hard module, which has no id
    for (const PhysData& physicalNode : node.physicalNodes())
      flowByPhysicalId[physicalNode.physNodeIndex] += physicalNode.sumFlowFromM2Node;
  }
  unsigned int index = 0;
  for (const auto& physicalNode : flowByPhysicalId)
    root.addPhysicalNode(index++, physicalNode.second);
}

// Each leaf node is a state of one physical node
void MemMapEquation::addPhysicalNodesOfLeafNodes()
{
  const LeafIds& ids = tree().leafIds();
  std::vector<unsigned int> physicalNodes(tree().numLeafNodes());
  for (unsigned int leaf = 0; leaf < physicalNodes.size(); ++leaf)
    physicalNodes[leaf] = ids.physicalId(leaf);
  const PhysicalNodeIndices indices(physicalNodes);
  for (unsigned int& physicalNode : physicalNodes)
    physicalNode = indices[physicalNode];
  m_numPhysicalNodes = indices.size();
  // Modules are the leaf nodes of a hard partition
  if (tree().leafNodes()[0]->isModule()) {
    for (InfoNode* leaf : tree().leafNodes())
      leaf->addPhysicalNode(physicalNodes[leaf->number], leaf->data.flow);
  } else {
    tree().leafData().setPhysicalNodes(std::move(physicalNodes));
  }
}

// The modules of a sub-network have the numbers of the network that it is a part of. Give them
// their own, from zero.
void MemMapEquation::renumberPhysicalNodes(InfoNode& root)
{
  std::vector<unsigned int> oldIndices;
  for (const InfoNode& node : root)
    forEachPhysicalNode(node, [&](const PhysData& physData) { oldIndices.push_back(physData.physNodeIndex); });
  const PhysicalNodeIndices indices(std::move(oldIndices));
  m_numPhysicalNodes = indices.size();
  if (indices.areTheIds())
    return;
  std::vector<unsigned int> physicalNodesOfLeafs = tree().leafData().physicalNodes();
  for (InfoNode& node : root) {
    if (!node.isModule()) {
      unsigned int& physicalNode = physicalNodesOfLeafs[node.number];
      physicalNode = indices[physicalNode];
      continue;
    }
    for (PhysData& physicalNode : node.ensurePhysicalNodes())
      physicalNode.physNodeIndex = indices[physicalNode.physNodeIndex];
  }
  tree().leafData().setPhysicalNodes(std::move(physicalNodesOfLeafs));
}

// Every module needs them, not only the leaf modules: removeSubModules() makes a module of
// modules a leaf module, and the codelength of that one reads its physical nodes. The columnar
// search does not, and it makes a tree in every trial.
void MemMapEquation::addPhysicalNodesOfModules(InfoNode& root)
{
  for (InfoNode& module : root.postOrder()) {
    if (module.isLeaf() || &module == &root || (m_onlyLeafModulesHavePhysicalNodes && !module.isLeafModule()))
      continue;
    std::map<unsigned int, double> flowByIndex;
    for (const InfoNode& node : module)
      forEachPhysicalNode(node, [&](const PhysData& physData) { flowByIndex[physData.physNodeIndex] += physData.sumFlowFromM2Node; });
    for (const auto& physicalNode : flowByIndex)
      module.addPhysicalNode(physicalNode.first, physicalNode.second);
  }
}

void MemMapEquation::initPhysicalNodes(InfoNode& root)
{
  if (root.physicalNodes().empty())
    addPhysicalNodesOfRoot(root);

  const auto firstLeaf = root.leafNodes().begin();
  const bool haveModules = firstLeaf.depth() > 1;
  const bool isNew = firstLeaf->isModule() ? firstLeaf->physicalNodes().empty() : tree().leafData().physicalNodes().empty();
  if (isNew) {
    Log(3) << "MemMapEquation::initPhysicalNodesOnOriginalNetwork()...\n";
    addPhysicalNodesOfLeafNodes();
  } else if (!haveModules) {
    Log(3) << "MemMapEquation::initPhysicalNodesOnSubNetwork()...\n";
    renumberPhysicalNodes(root);
  }
  if (haveModules)
    addPhysicalNodesOfModules(root);
}

void MemMapEquation::initPartitionOfPhysicalNodes(std::vector<InfoNode*>& nodes)
{
  Log(4) << "MemMapEquation::initPartitionOfPhysicalNodes()...\n";
  // Keep the memory of the lists, which a trial fills again many times
  m_physToModuleToMemNodes.resize(m_numPhysicalNodes);
  for (auto& moduleToMemNodes : m_physToModuleToMemNodes)
    moduleToMemNodes.clear();

  for (auto& n : nodes) {
    InfoNode& node = *n;
    unsigned int moduleIndex = node.index;

    forEachPhysicalNode(node, [&](const PhysData& physData) {
      m_physToModuleToMemNodes[physData.physNodeIndex].emplace_back(moduleIndex, 1, physData.sumFlowFromM2Node);
    });
  }

  // Keep each physical node's entries sorted by module id; the move and
  // codelength code relies on this for lookups and summation order.
  const auto byModule = [](const ModuleMemNodes& a, const ModuleMemNodes& b) { return a.module < b.module; };
  for (auto& moduleToMemNodes : m_physToModuleToMemNodes) {
    if (!std::is_sorted(moduleToMemNodes.begin(), moduleToMemNodes.end(), byModule))
      std::sort(moduleToMemNodes.begin(), moduleToMemNodes.end(), byModule);

    // Sum the nodes that start in the same module
    auto last = moduleToMemNodes.begin();
    for (auto it = moduleToMemNodes.begin(); it != moduleToMemNodes.end(); ++it) {
      if (it == last)
        continue;
      if (it->module == last->module) {
        ++last->numMemNodes;
        last->sumFlow += it->sumFlow;
      } else {
        *++last = *it;
      }
    }
    if (last != moduleToMemNodes.end())
      moduleToMemNodes.erase(last + 1, moduleToMemNodes.end());
    for (ModuleMemNodes& memNodes : moduleToMemNodes) {
      if (memNodes.numMemNodes > 1)
        memNodes.flowLogFlow = infomath::plogp(memNodes.sumFlow);
    }
  }
}

// ===================================================
// Codelength
// ===================================================

void MemMapEquation::calculateNodeFlow_log_nodeFlow()
{
  nodeFlow_log_nodeFlow = 0.0;
  for (unsigned int i = 0; i < m_numPhysicalNodes; ++i) {
    const ModuleToMemNodes& moduleToMemNodes = m_physToModuleToMemNodes[i];
    for (const auto& memNodes : moduleToMemNodes)
      nodeFlow_log_nodeFlow += memNodes.flowLogFlow;
  }
}

double MemMapEquation::calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const
{
  if (parent.physicalNodes().empty()) {
    return Base::calcCodelengthOnModuleOfLeafNodes(parent); // Infomap root node
  }

  double parentFlow = parent.data.flow;
  double parentExit = parent.data.exitFlow;
  double totalParentFlow = parentFlow + parentExit;
  if (totalParentFlow < 1e-16)
    return 0.0;

  double indexLength = 0.0;
  for (const PhysData& node : parent.physicalNodes())
    indexLength -= infomath::plogp(node.sumFlowFromM2Node / totalParentFlow);
  indexLength -= infomath::plogp(parentExit / totalParentFlow);

  indexLength *= totalParentFlow;

  return indexLength;
}

void MemMapEquation::addMemoryContributions(InfoNode& current,
                                            MemDeltaFlow& oldModuleDelta,
                                            MemDeltaFlow& newModuleDelta)
{
  forEachPhysicalNode(current, [&](const PhysData& physData) {
    const double physFlow = physData.sumFlowFromM2Node;
    const double plogpPhysFlow = infomath::plogp(physFlow);
    ModuleToMemNodes& moduleToMemNodes = m_physToModuleToMemNodes[physData.physNodeIndex];

    const auto oldModule = findOldModule(moduleToMemNodes, oldModuleDelta.module, physData.physNodeIndex);
    oldModuleDelta.sumDeltaPlogpPhysFlow += infomath::plogp(oldModule->sumFlow - physFlow) - oldModule->flowLogFlow;
    oldModuleDelta.sumPlogpPhysFlow += plogpPhysFlow;

    const auto newModule = findModuleMemNodes(moduleToMemNodes, newModuleDelta.module);
    const bool isInNewModule = newModule != moduleToMemNodes.end() && newModule->module == newModuleDelta.module;
    newModuleDelta.sumDeltaPlogpPhysFlow += isInNewModule ? infomath::plogp(newModule->sumFlow + physFlow) - newModule->flowLogFlow : plogpPhysFlow;
    newModuleDelta.sumPlogpPhysFlow += plogpPhysFlow;
  });
}

void MemMapEquation::addMemoryContributions(InfoNode& current,
                                            MemDeltaFlow& oldModuleDelta,
                                            VectorMap<MemDeltaFlow>& moduleDeltaFlow)
{
  // Overlapping modules
  /*
   * delta = old.first + new.first + old.second - new.second.
   * Two cases: (p(x) = plogp(x))
   * Moving to a module that already have that physical node: (old: p1, p2, new p3, moving p2 -> old:p1, new p2,p3)
   * Then old.second = new.second = plogp(physicalNodeSize) -> cancelation -> delta = p(p1) - p(p1+p2) + p(p2+p3) - p(p3)
   * Moving to a module that not have that physical node: (old: p1, p2, new -, moving p2 -> old: p1, new: p2)
   * Then new.first = new.second = 0 -> delta = p(p1) - p(p1+p2) + p(p2).
   */
  forEachPhysicalNode(current, [&](const PhysData& physData) {
    // The same for every module that holds this physical node
    const double physFlow = physData.sumFlowFromM2Node;
    const double plogpPhysFlow = infomath::plogp(physFlow);
    ModuleToMemNodes& moduleToMemNodes = m_physToModuleToMemNodes[physData.physNodeIndex];
    for (const auto& memNodes : moduleToMemNodes) {
      unsigned int moduleIndex = memNodes.module;
      if (moduleIndex == current.index) // From where the multiple assigned node is moved
      {
        oldModuleDelta.sumDeltaPlogpPhysFlow += infomath::plogp(memNodes.sumFlow - physFlow) - memNodes.flowLogFlow;
        oldModuleDelta.sumPlogpPhysFlow += plogpPhysFlow;
      } else // To where the multiple assigned node is moved
      {
        double sumDeltaPlogpPhysFlow = infomath::plogp(memNodes.sumFlow + physFlow) - memNodes.flowLogFlow;
        moduleDeltaFlow.add(moduleIndex, MemDeltaFlow(moduleIndex, 0.0, 0.0, sumDeltaPlogpPhysFlow, plogpPhysFlow));
      }
    }
  });
}

INFOMAP_HOT double MemMapEquation::getDeltaCodelengthOnMovingNode(InfoNode& current,
                                                                  MemDeltaFlow& oldModuleDelta,
                                                                  const OldSideTerms& oldSide,
                                                                  MemDeltaFlow& newModuleDelta,
                                                                  std::vector<ModuleFlowData>& moduleFlowData,
                                                                  std::vector<unsigned int>& moduleMembers)
{
  double deltaL = Base::getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, moduleFlowData, moduleMembers);

  // The physical-codebook old-side terms are already per-node constants:
  // addMemoryContributions() computed them once into oldModuleDelta.
  double delta_nodeFlow_log_nodeFlow = oldModuleDelta.sumDeltaPlogpPhysFlow + newModuleDelta.sumDeltaPlogpPhysFlow + oldModuleDelta.sumPlogpPhysFlow - newModuleDelta.sumPlogpPhysFlow;

  return deltaL - delta_nodeFlow_log_nodeFlow;
}

// ===================================================
// Consolidation
// ===================================================

void MemMapEquation::updateCodelengthOnMovingNode(InfoNode& current,
                                                  MemDeltaFlow& oldModuleDelta,
                                                  MemDeltaFlow& newModuleDelta,
                                                  std::vector<ModuleFlowData>& moduleFlowData,
                                                  std::vector<unsigned int>& moduleMembers)
{
  Base::updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, moduleFlowData, moduleMembers);
  updatePhysicalNodes(current, oldModuleDelta.module, newModuleDelta.module);

  double delta_nodeFlow_log_nodeFlow = oldModuleDelta.sumDeltaPlogpPhysFlow + newModuleDelta.sumDeltaPlogpPhysFlow + oldModuleDelta.sumPlogpPhysFlow - newModuleDelta.sumPlogpPhysFlow;

  nodeFlow_log_nodeFlow += delta_nodeFlow_log_nodeFlow;
  moduleCodelength -= delta_nodeFlow_log_nodeFlow;
  codelength -= delta_nodeFlow_log_nodeFlow;
}

void MemMapEquation::updatePhysicalNodes(InfoNode& current, unsigned int oldModuleIndex, unsigned int bestModuleIndex)
{
  // For all multiple assigned nodes
  forEachPhysicalNode(current, [&](const PhysData& physData) {
    ModuleToMemNodes& moduleToMemNodes = m_physToModuleToMemNodes[physData.physNodeIndex];

    // Remove contribution to old module
    auto overlapIt = findOldModule(moduleToMemNodes, oldModuleIndex, physData.physNodeIndex);
    if (--overlapIt->numMemNodes == 0)
      moduleToMemNodes.erase(overlapIt);
    else
      overlapIt->addFlow(-physData.sumFlowFromM2Node);

    // Add contribution to new module
    overlapIt = findModuleMemNodes(moduleToMemNodes, bestModuleIndex);
    if (overlapIt == moduleToMemNodes.end() || overlapIt->module != bestModuleIndex) {
      moduleToMemNodes.insert(overlapIt, ModuleMemNodes(bestModuleIndex, 1, physData.sumFlowFromM2Node));
    } else {
      ++overlapIt->numMemNodes;
      overlapIt->addFlow(physData.sumFlowFromM2Node);
    }
  });
}

void MemMapEquation::consolidateModules(std::vector<InfoNode*>& modules)
{
  for (unsigned int i = 0; i < m_numPhysicalNodes; ++i) {
    ModuleToMemNodes& modToMemNodes = m_physToModuleToMemNodes[i];
    for (unsigned int j = 0; j < modToMemNodes.size(); ++j) {
      // Sorted strictly increasing module ids guarantee no (module, phys) duplicates
      if (j > 0 && modToMemNodes[j].module <= modToMemNodes[j - 1].module)
        throw std::domain_error("MemMapEquation::consolidateModules(): a physical node is in a module more than once");

      modules[modToMemNodes[j].module]->addPhysicalNode(i, modToMemNodes[j].sumFlow);
    }
  }
}

} // namespace infomap
