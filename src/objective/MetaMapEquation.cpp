/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "MetaMapEquation.h"
#include "../config/Config.h"
#include "../core/FlowData.h"
#include "../core/InfoNode.h"
#include "../network/StateNetwork.h"
#include "../utils/InfomapError.h"
#include "../utils/Log.h"
#include "../utils/convert.h"
#include "../utils/infomath.h"

#include <iterator>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <vector>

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

void MetaMapEquation::print(std::ostream& out) const
{
  out << indexCodelength << " + " << moduleCodelength << " + " << metaCodelength * metaDataRate << " = " << text::toPrecision(getCodelength());
}

// ===================================================
// Init
// ===================================================

void MetaMapEquation::checkSupported(const Config& config) const
{
  // It does not follow teleportation that depends on where it starts
  if (config.isRegularizedMultilayerFlow() && !config.columnarSearch)
    throw InfomapError(ExitCode::InvalidArguments, "--regularized with multilayer input does not support meta data");
  if (config.isRegularizedMemoryFlow() && !config.columnarSearch)
    throw InfomapError(ExitCode::InvalidArguments, "--regularized with a memory network does not support meta data");
}

void MetaMapEquation::initLeafNodes(InfoNode& root, const StateNetwork& network, const NetworkFlow& /*flow*/)
{
  for (InfoNode& node : root) {
    const auto meta = network.metaData().find(tree().leafIds().stateId(node.number));
    tree().ensureExtras(node).metaData = meta != network.metaData().end() ? meta->second : std::vector<int>(m_numDimensions, -1);
  }
}

void MetaMapEquation::init(const Config& config)
{
  m_numDimensions = config.numMetaDataDimensions;
  Base::init(config);
  metaDataRate = config.metaDataRate;
  weightByFlow = !config.unweightedMetaData;
}

void MetaMapEquation::initTree(InfoNode& root)
{
  initMetaNodes(root);
}

void MetaMapEquation::initNetwork(InfoNode& root)
{
  Base::initNetwork(root);
  if (m_isPartOfNetwork)
    return;
  // Unweighted meta data weighs each leaf 1/N. A tree read with cluster data leaves
  // the top modules as root's children, so count the leaves, not the children.
  const auto leafNodes = root.leafNodes();
  m_numNodesOfNetwork = root.isLeaf() ? 0.0 : static_cast<double>(std::distance(leafNodes.begin(), leafNodes.end()));
}

void MetaMapEquation::initPartition(const std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  initPartitionOfMetaNodes(nodes);
  Base::initPartition(nodes, moduleFlowData);

  // Treat each node as a single module
  metaCodelength = std::accumulate(m_moduleMeta.begin(), m_moduleMeta.end(), 0.0, [](double sum, const auto& moduleMeta) { return sum + moduleMeta.codelength; });
}

const MetaCollection* MetaMapEquation::metaCollectionOf(const InfoNode& node) const noexcept { return tree().extras(node).metaCollection.get(); }

MetaCollection& MetaMapEquation::ensureMetaCollection(InfoNode& node)
{
  auto& collection = tree().ensureExtras(node).metaCollection;
  if (collection == nullptr)
    collection = std::make_unique<MetaCollection>();
  return *collection;
}

void MetaMapEquation::addMetaDataOf(const InfoNode& node, MetaCollection& collection) const
{
  // A node with a collection is a module, or a leaf that a module was collapsed to
  const ObjectiveExtras& extras = tree().extras(node);
  if (extras.metaCollection != nullptr && !extras.metaCollection->empty())
    collection.add(*extras.metaCollection);
  else if (!extras.metaData.empty())
    collection.add(static_cast<unsigned int>(extras.metaData[0]), weightByFlow ? node.data.flow : 1.0 / m_numNodesOfNetwork);
  else
    throw std::length_error("A node is missing meta data using MetaMapEquation");
}

void MetaMapEquation::initMetaNodes(InfoNode& root)
{
  const MetaCollection* ofFirstChild = metaCollectionOf(*root.firstChild());
  if (ofFirstChild != nullptr && !ofFirstChild->empty())
    return;
  Log(3) << "MetaMapEquation::initMetaNodes()...\n";
  // The children come before their parent
  for (InfoNode& node : root.postOrder()) {
    if (!node.isRoot() && (node.isLeaf() || metaCollectionOf(node) != nullptr))
      addMetaDataOf(node, ensureMetaCollection(*node.parent()));
  }
}

void MetaMapEquation::initPartitionOfMetaNodes(const std::vector<InfoNode*>& nodes)
{
  Log(4) << "MetaMapEquation::initPartitionOfMetaNodes()...\n";
  m_moduleMeta.assign(nodes.size(), ModuleMeta());

  for (InfoNode* node : nodes) {
    MetaCollection& ofNode = ensureMetaCollection(*node);
    if (ofNode.empty()) {
      MetaCollection collection;
      addMetaDataOf(*node, collection);
      ofNode.add(collection);
    }
    // Each node is a module of its own here
    m_moduleMeta[node->index] = { ofNode, ofNode.calculateEntropy() };
  }
}

// ===================================================
// Codelength
// ===================================================

double MetaMapEquation::calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const
{
  double indexLength = Base::calcCodelengthOnModuleOfLeafNodes(parent);

  MetaCollection metaCollection;
  for (const InfoNode& node : parent)
    addMetaDataOf(node, metaCollection);
  const double moduleMetaCodelength = metaCollection.calculateEntropy();

  return indexLength + metaDataRate * moduleMetaCodelength;
}

INFOMAP_HOT double MetaMapEquation::getDeltaCodelengthOnMovingNode(InfoNode& current,
                                                                   DeltaFlow& oldModuleDelta,
                                                                   const OldSideTerms& oldSide,
                                                                   DeltaFlow& newModuleDelta,
                                                                   std::vector<ModuleFlowData>& moduleFlowData,
                                                                   std::vector<unsigned int>& moduleMembers)
{
  double deltaL = Base::getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, moduleFlowData, moduleMembers);

  const double deltaMetaL = calcDeltaMetaCodelength(current, oldModuleDelta.module, oldSide.ownTerm, newModuleDelta.module);

  return deltaL + deltaMetaL * metaDataRate;
}

OldSideTerms MetaMapEquation::hoistOldSide(InfoNode& current, DeltaFlow& oldModuleDelta, std::vector<ModuleFlowData>& moduleFlowData)
{
  OldSideTerms oldSide = Base::hoistOldSide(current, oldModuleDelta, moduleFlowData);
  oldSide.ownTerm = calcModuleCodelengthWith(oldModuleDelta.module, current, -1);
  // Metadata coded together never takes less than coded apart, so the new module grows by at
  // least what the node's own metadata takes
  const MetaCollection* nodeMeta = metaCollectionOf(current);
  const double nodeCodelength = nodeMeta == nullptr ? 0.0 : nodeMeta->calculateEntropy();
  oldSide.leastOwnDelta = metaDataRate * (oldSide.ownTerm - m_moduleMeta[oldModuleDelta.module].codelength + nodeCodelength);
  return oldSide;
}

double MetaMapEquation::calcModuleCodelengthWith(unsigned int module, const InfoNode& node, int sign) const
{
  const ModuleMeta& moduleMeta = m_moduleMeta[module];
  const MetaCollection* nodeMeta = metaCollectionOf(node);
  if (nodeMeta == nullptr)
    return moduleMeta.codelength;

  // Score the module as if the node were added or removed, without touching the collection.
  // Adding and then removing it again would leave a rounding residue on every evaluation.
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
  const MetaCollection* nodeMeta = metaCollectionOf(current);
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

void MetaMapEquation::consolidateModules(const std::vector<InfoNode*>& modules)
{
  // Index by position: modules[i] is the module m_moduleMeta[i] tracked.
  // module->index has already been overwritten with the former module's index when
  // coarse-tune consolidates sub-modules.
  for (unsigned int moduleIndex = 0; moduleIndex < modules.size(); ++moduleIndex) {
    if (modules[moduleIndex] == nullptr)
      continue;
    modules[moduleIndex]->ensureExtras().metaCollection = std::make_unique<MetaCollection>(m_moduleMeta[moduleIndex].collection);
  }
}

} // namespace infomap
