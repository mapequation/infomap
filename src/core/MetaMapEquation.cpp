/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "MetaMapEquation.h"
#include "FlowData.h"
#include "InfoNode.h"
#include "../utils/Log.h"

#include <memory>
#include <vector>
#include <utility>

namespace infomap {

double MetaMapEquation::getModuleCodelength() const
{
  return moduleCodelength + metaCodelength * metaDataRate;
}

double MetaMapEquation::getCodelength() const
{
  return codelength + metaCodelength * metaDataRate;
}

// ===================================================
// IO
// ===================================================

std::ostream& MetaMapEquation::print(std::ostream& out) const
{
  return out << indexCodelength << " + " << moduleCodelength << " + " << metaCodelength << " = " << io::toPrecision(getCodelength());
}

std::ostream& operator<<(std::ostream& out, const MetaMapEquation& mapEq)
{
  return mapEq.print(out);
}

// ===================================================
// Init
// ===================================================

void MetaMapEquation::init(const Config& config)
{
  Log(3) << "MetaMapEquation::init()...\n";
  Base::init(config);
  numMetaDataDimensions = config.numMetaDataDimensions;
  metaDataRate = config.metaDataRate;
  weightByFlow = !config.unweightedMetaData;
}

void MetaMapEquation::initTree(InfoNode& root)
{
  Log(3) << "MetaMapEquation::initTree()...\n";
  initMetaNodes(root);
}

void MetaMapEquation::initNetwork(InfoNode& root)
{
  Log(3) << "MetaMapEquation::initNetwork()...\n";
  Base::initNetwork(root);
  // Unweighted meta data weighs each leaf 1/N. A tree read with cluster data leaves
  // the top modules as root's children, so count the leaves, not the children (#1271).
  unsigned int numLeafNodes = 0;
  if (root.firstChild != nullptr) {
    for (auto it(root.begin_leaf_nodes()); !it.isEnd(); ++it)
      ++numLeafNodes;
  }
  m_unweightedNodeFlow = 1.0 / numLeafNodes;
}

void MetaMapEquation::initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  initPartitionOfMetaNodes(nodes);
  calculateCodelength(nodes, moduleFlowData);
}

void MetaMapEquation::initMetaNodes(InfoNode& root)
{
  bool notInitiated = !root.firstChild->hasMetaCollection() || root.firstChild->metaCollection().empty();
  if (notInitiated) {
    Log(3) << "MetaMapEquation::initMetaNodes()...\n";

    for (auto it = root.begin_post_depth_first(); !it.isEnd(); ++it) {
      auto& node = *it;
      if (node.isRoot()) {
        break;
      }
      if (node.isLeaf()) {
        if (!node.metaData().empty()) {
          // TODO: Use flow here and move weightByFlow choice to metaCollection, using flowCount?
          double flow = weightByFlow ? node.data.flow : m_unweightedNodeFlow;
          node.parent->ensureMetaCollection().add(static_cast<unsigned int>(node.metaData()[0]), flow);
        } else if (node.hasMetaCollection()) {
          // A collapsed hard module is a leaf with its nodes' meta data already collected.
          node.parent->ensureMetaCollection().add(node.metaCollection());
        } else {
          throw std::length_error("A node is missing meta data using MetaMapEquation");
        }
      } else if (node.hasMetaCollection()) {
        node.parent->ensureMetaCollection().add(node.metaCollection());
      }
    }
  }
}

void MetaMapEquation::initPartitionOfMetaNodes(std::vector<InfoNode*>& nodes)
{
  Log(4) << "MetaMapEquation::initPartitionOfMetaNodes()...\n";
  m_moduleMeta.assign(nodes.size(), ModuleMeta());

  for (auto& n : nodes) {
    InfoNode& node = *n;
    unsigned int moduleIndex = node.index; // Assume unique module index for all nodes in this initiation phase
    if (!node.hasMetaCollection() || node.metaCollection().empty()) {
      if (!node.metaData().empty()) {
        double flow = weightByFlow ? node.data.flow : m_unweightedNodeFlow;
        node.ensureMetaCollection().add(static_cast<unsigned int>(node.metaData()[0]), flow);
      } else
        throw std::length_error("A node is missing meta data using MetaMapEquation");
    }
    m_moduleMeta[moduleIndex] = { node.metaCollection(), node.metaCollection().calculateEntropy() };
  }
}

// ===================================================
// Codelength
// ===================================================

void MetaMapEquation::calculateCodelength(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  calculateCodelengthTerms(nodes, moduleFlowData);

  calculateCodelengthFromCodelengthTerms();

  metaCodelength = 0.0;

  // Treat each node as a single module
  for (const auto& moduleMeta : m_moduleMeta)
    metaCodelength += moduleMeta.codelength;
}

double MetaMapEquation::calcCodelength(const InfoNode& parent) const
{
  return parent.isLeafModule() ? calcCodelengthOnModuleOfLeafNodes(parent) : Base::calcCodelengthOnModuleOfModules(parent);
}

double MetaMapEquation::calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const
{
  double indexLength = Base::calcCodelength(parent);

  // Meta addition
  MetaCollection metaCollection;
  for (const InfoNode& node : parent) {
    if (node.hasMetaCollection() && !node.metaCollection().empty())
      metaCollection.add(node.metaCollection());
    else
      metaCollection.add(static_cast<unsigned int>(node.metaData()[0]), weightByFlow ? node.data.flow : m_unweightedNodeFlow); // TODO: Initiate to collection and use all dimensions
  }

  double _metaCodelength = metaCollection.calculateEntropy();

  return indexLength + metaDataRate * _metaCodelength;
}

INFOMAP_HOT double MetaMapEquation::getDeltaCodelengthOnMovingNode(InfoNode& current,
                                                                   DeltaFlow& oldModuleDelta,
                                                                   DeltaFlow& newModuleDelta,
                                                                   std::vector<ModuleFlowData>& moduleFlowData,
                                                                   std::vector<unsigned int>& moduleMembers)
{
  double deltaL = Base::getDeltaCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, moduleFlowData, moduleMembers);

  const double deltaMetaL = calcDeltaMetaCodelength(current, oldModuleDelta.module, calcModuleCodelengthWith(oldModuleDelta.module, current, -1), newModuleDelta.module);

  return deltaL + deltaMetaL * metaDataRate;
}

INFOMAP_HOT double MetaMapEquation::getDeltaCodelengthOnMovingNodeHoisted(InfoNode& current,
                                                                          DeltaFlow& oldModuleDelta,
                                                                          const OldSideTerms& oldSide,
                                                                          DeltaFlow& newModuleDelta,
                                                                          std::vector<ModuleFlowData>& moduleFlowData,
                                                                          std::vector<unsigned int>& moduleMembers)
{
  double deltaL = Base::getDeltaCodelengthOnMovingNodeHoisted(current, oldModuleDelta, oldSide, newModuleDelta, moduleFlowData, moduleMembers);

  const double deltaMetaL = calcDeltaMetaCodelength(current, oldModuleDelta.module, oldSide.ownTerm, newModuleDelta.module);

  return deltaL + deltaMetaL * metaDataRate;
}

OldSideTerms MetaMapEquation::hoistOldSide(InfoNode& current, DeltaFlow& oldModuleDelta, std::vector<FlowDataType>& moduleFlowData)
{
  OldSideTerms oldSide = Base::hoistOldSide(current, oldModuleDelta, moduleFlowData);
  oldSide.ownTerm = calcModuleCodelengthWith(oldModuleDelta.module, current, -1);
  // Metadata coded together never takes less than coded apart, so the new module grows by at
  // least what the node's own metadata takes
  const MetaCollection* nodeMeta = current.metaCollectionPtr();
  const double nodeCodelength = nodeMeta == nullptr ? 0.0 : nodeMeta->calculateEntropy();
  oldSide.leastOwnDelta = metaDataRate * (oldSide.ownTerm - m_moduleMeta[oldModuleDelta.module].codelength + nodeCodelength);
  return oldSide;
}

double MetaMapEquation::calcModuleCodelengthWith(unsigned int module, const InfoNode& node, int sign) const
{
  const ModuleMeta& moduleMeta = m_moduleMeta[module];
  const MetaCollection* nodeMeta = node.metaCollectionPtr();
  if (nodeMeta == nullptr)
    return moduleMeta.codelength;

  // Score the module as if the node were added or removed, without touching the collection.
  // Adding and then removing it again left a rounding residue behind on every evaluation,
  // which drifted the metadata term down by a few ULPs per pass (#1134).
  return moduleMeta.collection.calculateEntropyWith(*nodeMeta, sign);
}

double MetaMapEquation::calcDeltaMetaCodelength(const InfoNode& current, unsigned int oldModule, double oldModuleCodelengthWithoutNode, unsigned int newModule) const
{
  return oldModuleCodelengthWithoutNode + calcModuleCodelengthWith(newModule, current, 1)
      - m_moduleMeta[oldModule].codelength - m_moduleMeta[newModule].codelength;
}

// ===================================================
// Consolidation
// ===================================================

void MetaMapEquation::updateCodelengthOnMovingNode(InfoNode& current,
                                                   DeltaFlow& oldModuleDelta,
                                                   DeltaFlow& newModuleDelta,
                                                   std::vector<ModuleFlowData>& moduleFlowData,
                                                   std::vector<unsigned int>& moduleMembers)
{
  Base::updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, moduleFlowData, moduleMembers);

  ModuleMeta& oldModule = m_moduleMeta[oldModuleDelta.module];
  ModuleMeta& newModule = m_moduleMeta[newModuleDelta.module];
  const double codelengthBefore = oldModule.codelength + newModule.codelength;

  updateMetaData(current, oldModuleDelta.module, newModuleDelta.module);

  metaCodelength += oldModule.codelength + newModule.codelength - codelengthBefore;
}

void MetaMapEquation::updateMetaData(InfoNode& current, unsigned int oldModuleIndex, unsigned int bestModuleIndex)
{
  const MetaCollection* nodeMeta = current.metaCollectionPtr();
  if (nodeMeta == nullptr)
    return;

  // Remove meta id from old module (can be a set of meta ids when moving submodules in coarse tune)
  ModuleMeta& oldModule = m_moduleMeta[oldModuleIndex];
  oldModule.collection.remove(*nodeMeta);
  oldModule.codelength = oldModule.collection.calculateEntropy();

  // Add meta id to new module
  ModuleMeta& newModule = m_moduleMeta[bestModuleIndex];
  newModule.collection.add(*nodeMeta);
  newModule.codelength = newModule.collection.calculateEntropy();
}

void MetaMapEquation::consolidateModules(std::vector<InfoNode*>& modules)
{
  // Index by position: modules[i] is the module m_moduleMeta[i] tracked.
  // module->index has already been overwritten with the former module's index when
  // coarse-tune consolidates sub-modules (#1138).
  for (unsigned int moduleIndex = 0; moduleIndex < modules.size(); ++moduleIndex) {
    if (modules[moduleIndex] == nullptr)
      continue;
    modules[moduleIndex]->ensureExtras().metaCollection = std::make_unique<MetaCollection>(m_moduleMeta[moduleIndex].collection);
  }
}

// ===================================================
// Debug
// ===================================================

void MetaMapEquation::printDebug() const
{
  Log() << "MetaMapEquation\n";
  Base::printDebug();
}

} // namespace infomap
