/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "BiasedMapEquation.h"
#include "OptionalTerms.h"
#include "../config/Config.h"
#include "../core/FlowData.h"
#include "../core/InfoNode.h"
#include "../network/StateNetwork.h"
#include "../utils/convert.h"
#include "../utils/infomath.h"

#include <vector>
#include <algorithm>

namespace infomap {

// Can the walker ever leave this module, i.e. does its codebook hold an exit
// codeword? Leaving a module means emitting its exit codeword and then entering
// a sibling somewhere further up, so a module that is its parent's only child
// can only be left if that parent can be left. The root of the whole network can
// never be left, so a chain of only-children below it has no exit codeword anywhere
// along it. The root of a sub-network stands for a module of another tree.
bool BiasedMapEquation::hasExitCodeword(const InfoNode& module) const
{
  for (const InfoNode* node = &module; node->parent() != nullptr; node = node->parent()) {
    if (node->parent()->childDegree() > 1)
      return true;
  }
  return m_networkCanBeLeft;
}

// Free parameters of the codebook this tree node owns: one codeword per child
// plus an exit codeword, if there is one (see hasExitCodeword), minus one for the
// codebook's own normalisation. The root owns the index codebook.
double BiasedMapEquation::calcCodebookFreeParameters(const InfoNode& parent) const
{
  const double numCodewords = static_cast<double>(parent.childDegree()) + (hasExitCodeword(parent) ? 1.0 : 0.0);
  return std::max(numCodewords - 1, 0.0);
}

void BiasedMapEquation::setNetworkProperties(const StateNetwork& network, bool undirectedLinks)
{
  m_sampleSize = entropyBiasSampleSize(network, undirectedLinks);
  m_numNodes = network.numNodes();
}

double BiasedMapEquation::getIndexCodelength() const
{
  return indexCodelength + indexEntropyBiasCorrection;
}

double BiasedMapEquation::getModuleCodelength() const
{
  return moduleCodelength + biasedCost + moduleEntropyBiasCorrection;
}

double BiasedMapEquation::getCodelength() const
{
  return codelength + biasedCost + getEntropyBiasCorrection();
}

double BiasedMapEquation::getEntropyBiasCorrection() const
{
  return indexEntropyBiasCorrection + moduleEntropyBiasCorrection;
}

// ===================================================
// IO
// ===================================================

void BiasedMapEquation::print(std::ostream& out) const
{
  out << indexCodelength << " + " << moduleCodelength;
  if (m_parameters.preferredNumModules != 0) {
    out << " + " << biasedCost;
  }
  if (m_parameters.useEntropyBiasCorrection) {
    out << " + " << getEntropyBiasCorrection();
  }
  out << " = " << text::toPrecision(getCodelength());
}

// ===================================================
// Init
// ===================================================

void BiasedMapEquation::init(const Config& config)
{
  Base::init(config);
  m_parameters.preferredNumModules = config.preferredNumberOfModules;
  m_parameters.useEntropyBiasCorrection = config.entropyBiasCorrection;
  m_parameters.entropyBiasCorrectionMultiplier = config.entropyBiasCorrectionMultiplier;
}

void BiasedMapEquation::initSubNetwork(InfoNode& root)
{
  Base::initSubNetwork(root);
  // A sub-network can leave out nodes without links, which are then outside it. The module that it
  // stands for can itself be in a sub-network, and so on up to the whole one. That one cannot be
  // left, so neither can the network of its top modules.
  const InfoNode* node = root.owner();
  m_networkCanBeLeft = node != nullptr && node->childDegree() > tree().numLeafNodes();
  while (node != nullptr && !m_networkCanBeLeft) {
    m_networkCanBeLeft = node->parent() != nullptr && node->parent()->childDegree() > 1;
    node = node->parent() != nullptr ? node->parent() : node->owner();
  }
}

void BiasedMapEquation::initPartition(const std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  Base::initPartition(nodes, moduleFlowData);
  setNumModules(static_cast<unsigned int>(nodes.size()));
}

void BiasedMapEquation::initPartitionFromModules(const std::vector<InfoNode*>& nodes, const std::vector<ModuleFlowData>& moduleFlowData, unsigned int numModules)
{
  Base::initPartitionFromModules(nodes, moduleFlowData, numModules);
  setNumModules(numModules);
}

// ===================================================
// Codelength
// ===================================================

double BiasedMapEquation::calcNumModuleCost(unsigned int numModules) const
{
  if (m_parameters.preferredNumModules == 0) return 0;
  return preferredModulesCost(static_cast<int>(numModules), static_cast<int>(m_parameters.preferredNumModules));
}

// The derivation is in OptionalTerms.h
double BiasedMapEquation::bitsPerFreeParameter() const
{
  return entropyBiasPerParameter(m_parameters.entropyBiasCorrectionMultiplier, m_sampleSize);
}

double BiasedMapEquation::calcIndexEntropyBiasCorrection(unsigned int numModules) const
{
  // One codeword per module, so numModules - 1 free parameters -- and none at all
  // for a single module, whose index codebook is never used. That of a sub-network
  // also holds the exit codeword of the module it stands for.
  if (!m_parameters.useEntropyBiasCorrection)
    return 0;
  const double numCodewords = static_cast<double>(numModules) + (m_networkCanBeLeft ? 1.0 : 0.0);
  return bitsPerFreeParameter() * std::max(numCodewords - 1, 0.0);
}

double BiasedMapEquation::calcModuleEntropyBiasCorrection(unsigned int numModules) const
{
  // Each module codebook holds a codeword per node plus an exit codeword, i.e.
  // (n_i + 1) - 1 = n_i free parameters, summing to numNodes over the partition.
  // The alphabet is the one the partition declares, not the one this sample
  // happens to exercise: a node or a boundary link that no walk step touched is
  // unobserved, not impossible, which is the premise the correction exists to
  // serve. The single exception is impossible by construction rather than
  // unobserved -- one module holding the whole network can never be exited, so
  // that codeword does not exist and the partition has one parameter less.
  if (!m_parameters.useEntropyBiasCorrection)
    return 0;
  const double numParameters = numModules == 1 && !m_networkCanBeLeft ? std::max(m_numNodes - 1.0, 0.0) : m_numNodes;
  return bitsPerFreeParameter() * numParameters;
}

double BiasedMapEquation::calcEntropyBiasCorrection(unsigned int numModules) const
{
  return calcIndexEntropyBiasCorrection(numModules) + calcModuleEntropyBiasCorrection(numModules);
}

double BiasedMapEquation::calcDeltaEntropyBiasCorrection(int deltaNumModules) const
{
  return calcEntropyBiasCorrection(numModulesAfterMove(deltaNumModules)) - getEntropyBiasCorrection();
}

void BiasedMapEquation::setNumModules(unsigned int numModules)
{
  currentNumModules = numModules;

  biasedCost = calcNumModuleCost(currentNumModules);

  indexEntropyBiasCorrection = calcIndexEntropyBiasCorrection(currentNumModules);
  moduleEntropyBiasCorrection = calcModuleEntropyBiasCorrection(currentNumModules);
}

// Charged once for the whole tree, not per node. biasedCost is a single scalar in
// |K - K_pref|, so there is no share of it for calcCodelength to return, and
// the score of the tree has to add it. Takes the count
// from the caller rather than from currentNumModules so a partition that was
// materialized rather than searched is charged for the modules it actually has, and
// so the one-level reference can price a module count its bare root does not show.
double BiasedMapEquation::calcTreeCodelengthCost(unsigned int numTopModules) const
{
  return calcNumModuleCost(numTopModules);
}

double BiasedMapEquation::calcCodelengthOnModuleOfModules(const InfoNode& parent) const
{
  double L = Base::calcCodelengthOnModuleOfModules(parent);
  if (!m_parameters.useEntropyBiasCorrection)
    return L;

  // This recompute and the tracked value agree on two-level trees but not on
  // deeper ones. The tracked side charges every codebook that a two-level partition
  // has: numNodes and, for the index codebook, numModules - 1 or one more in a
  // sub-network that can be left. This recompute walks the whole tree, so it also
  // charges the intermediate module-of-modules codebooks, one free parameter per
  // non-root module-of-modules more. This side is the
  // correct one. Making the tracked side tree-aware would change what the search
  // minimises, not what it reports: the recursive search reports a deep tree from
  // terms priced in that tree, as this function does.
  return L + bitsPerFreeParameter() * calcCodebookFreeParameters(parent);
}

double BiasedMapEquation::calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const
{
  double L = Base::calcCodelengthOnModuleOfLeafNodes(parent);
  if (!m_parameters.useEntropyBiasCorrection)
    return L;

  return L + bitsPerFreeParameter() * calcCodebookFreeParameters(parent);
}

// The post-move module count. deltaNumModules is -1, 0 or +1, and a removal
// requires the node's old module to be its last member -- which needs a second,
// non-empty module to move into -- so the count cannot drop below one. Computed
// through int to keep the unsigned-wrap question out of the reader's way.
unsigned int BiasedMapEquation::numModulesAfterMove(int deltaNumModules) const
{
  return static_cast<unsigned int>(static_cast<int>(currentNumModules) + deltaNumModules);
}

int BiasedMapEquation::getDeltaNumModulesIfMoving(unsigned int oldModule,
                                                  unsigned int newModule,
                                                  std::vector<unsigned int>& moduleMembers)
{
  bool removeOld = moduleMembers[oldModule] == 1;
  bool createNew = moduleMembers[newModule] == 0;
  int deltaNumModules = removeOld && !createNew ? -1 : (!removeOld && createNew ? 1 : 0);
  return deltaNumModules;
}

INFOMAP_HOT double BiasedMapEquation::getDeltaCodelengthOnMovingNode(InfoNode& current,
                                                                     DeltaFlow& oldModuleDelta,
                                                                     const OldSideTerms& oldSide,
                                                                     DeltaFlow& newModuleDelta,
                                                                     std::vector<ModuleFlowData>& moduleFlowData,
                                                                     std::vector<unsigned int>& moduleMembers)
{
  double deltaL = Base::getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, moduleFlowData, moduleMembers);

  // The two terms have independent switches
  if (m_parameters.preferredNumModules == 0 && !m_parameters.useEntropyBiasCorrection)
    return deltaL;

  int deltaNumModules = getDeltaNumModulesIfMoving(oldModuleDelta.module, newModuleDelta.module, moduleMembers);

  double deltaBiasedCost = m_parameters.preferredNumModules == 0
      ? 0.0
      : calcNumModuleCost(numModulesAfterMove(deltaNumModules)) - biasedCost;

  return deltaL + deltaBiasedCost + calcDeltaEntropyBiasCorrection(deltaNumModules);
}

// ===================================================
// Consolidation
// ===================================================

void BiasedMapEquation::updateCodelengthOnMovingNode(InfoNode& current,
                                                     DeltaFlow& oldModuleDelta,
                                                     DeltaFlow& newModuleDelta,
                                                     std::vector<ModuleFlowData>& moduleFlowData,
                                                     std::vector<unsigned int>& moduleMembers)
{
  Base::updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, moduleFlowData, moduleMembers);

  // Must match getDeltaCodelengthOnMovingNode's guard exactly: if the delta
  // accounts for a term, the accepted move has to update the state that term is
  // computed from. Widening the delta guard while leaving this one on
  // m_parameters.preferredNumModules would leave currentNumModules and
  // indexEntropyBiasCorrection frozen at their initPartition values, so every
  // later delta would be measured against a stale module count.
  if (m_parameters.preferredNumModules == 0 && !m_parameters.useEntropyBiasCorrection)
    return;

  int deltaNumModules = getDeltaNumModulesIfMoving(oldModuleDelta.module, newModuleDelta.module, moduleMembers);

  setNumModules(numModulesAfterMove(deltaNumModules));
}

void BiasedMapEquation::consolidateModules(const std::vector<InfoNode*>& modules)
{
  const auto numEmpty = std::count(modules.begin(), modules.end(), nullptr);
  currentNumModules = static_cast<unsigned int>(modules.size()) - static_cast<unsigned int>(numEmpty);
}

} // namespace infomap
