/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION

#include "LossyMapEquation.h"
#include "../core/InfoEdge.h"
#include "../core/InfoNode.h"
#include "../network/StateNetwork.h"
#include "../utils/InfomapError.h"
#include "../utils/Log.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <unordered_map>
#include <vector>

namespace infomap {

// ===================================================
// Init
// ===================================================

void LossyMapEquation::checkSupported(const Config& config) const
{
  // Config::adaptDefaults validates the constraints decidable from the flags alone
  // (teleportation, regularization, Markov time, --meta-data, an explicitly directed
  // flow model). Every input-derived constraint is validated here, because the input
  // type is not known at parse time: for memory and multilayer input this is the sole
  // check rather than a second line of defence, and it is also what catches meta-data
  // dimensions read from the file. Every objective is asked when it is made, so an
  // embedder calling initNetwork directly is caught here too.
  //
  // The flow-model clause is narrower than it reads, and a directed edge list is not
  // what reaches it: *Arcs under an undirected flow model is parsed as undirected and
  // the model stays undirected. After parsing, flowModel is written by
  // classifyNetwork() and by the two config setters setDirected()/setFlowModel().
  // classifyNetwork() writes it only when the network was marked as directed input,
  // which happens solely in multilayer expansion; that normally throws on the clause
  // above instead, because expansion assigns state ids that differ from the physical
  // ids, and gets past it only when the expanded map is identity, leaving
  // haveMemoryInput() false so that the settings say neither state nor multilayer input
  // (fixture intra_identity_states.net). The setters reach this guard because
  // adaptDefaults() runs while a Config is built from flags and never again: on a
  // constructed instance nothing re-validates, so setDirected(true) and
  // setFlowModel(directed) land here rather than at parse time. So does an embedder
  // assigning flowModel on a Config directly, which leaves flowModelIsSet false and is
  // invisible to adaptDefaults even in the Config-then-adaptDefaults order. All four
  // routes are pinned in test_lossy.cpp.
  if (config.haveMetaData() || config.haveMemory() || config.isMultilayerNetwork())
    throw InfomapError(ExitCode::InvalidArguments, "--lossy does not support memory, multilayer or meta-data input");
  // undirdir has an undirected steady state but a directed coding, which the lossy
  // objective does not price, and the flag check rejects it too.
  if (!config.isUndirectedClustering())
    throw InfomapError(ExitCode::InvalidArguments, "--lossy requires undirected flow");
}

void LossyMapEquation::init(const Config& config)
{
  Base::init(config);
  m_lambda = config.lossyLambda;
}

bool LossyMapEquation::isNoiseModule(const InfoNode& module) const
{
  const double loss = infomath::plogp(module.data.flow) - module.objectiveData.lossyFlowLogFlow;
  return loss > m_lambda * module.objectiveData.lossyEntropy + 1e-12;
}

void LossyMapEquation::initLeafNodes(InfoNode& /*root*/, const StateNetwork& network)
{
  m_selfLinkFlow.clear();
  network.forEachCodedLink([&](unsigned int source, unsigned int target, double flow) {
    if (source != target)
      return;
    m_selfLinkFlow.resize(network.numNodes(), 0.0);
    // The flow of a link between two nodes is that of the steps both ways, and a self-link has only one
    m_selfLinkFlow[source] += 2 * flow;
  });
}

void LossyMapEquation::initNetwork(InfoNode& root)
{
  Base::initNetwork(root);

  // Sub-Infomap networks are cloned from one module of the full network and lack the
  // links leaving the module, so recomputing h_alpha there would understate the
  // distortion; the cloned nodes already carry the full-network values,
  // and the module that they are in carries the totals.
  if (root.owner() != nullptr) {
    root.copyObjectiveData(*root.owner());
    return;
  }

  // Compute each leaf node's share of the Markov entropy rate, p_alpha * h_alpha,
  // and its plogp(p_alpha), from edge weights. h_alpha is the entropy of the walk's
  // transition over the node itself, if it has a self-link, and its distinct
  // neighbours, so aggregate edge weights per
  // neighbour first: an undirected edge may reach the node as both an out- and an
  // in-edge (when the input lists the link in both directions) and genuine parallel
  // edges may repeat a neighbour; summing per neighbour makes h_alpha independent of
  // how the same undirected adjacency was written. Accumulate the totals on the root
  // so they survive tree rewrites that bypass consolidateModules.
  root.objectiveData.lossyEntropy = 0.0;
  root.objectiveData.lossyFlowLogFlow = 0.0;
  //
  // The weights are summed in the order of the edges. The map is only for lookup, as its
  // iteration order is that of the standard library.
  std::unordered_map<unsigned int, std::size_t> neighborPosition;
  std::vector<double> neighborWeight;
  for (InfoNode& node : root) {
    neighborPosition.clear();
    neighborWeight.clear();
    auto addWeight = [&](const InfoEdge& e) {
      const auto inserted = neighborPosition.emplace(e.neighbour, neighborWeight.size());
      if (inserted.second)
        neighborWeight.push_back(e.flow());
      else
        neighborWeight[inserted.first->second] += e.flow();
    };
    for (const InfoEdge& e : node.outEdges())
      addWeight(e);
    for (const InfoEdge& e : node.inEdges())
      addWeight(e);
    if (!m_selfLinkFlow.empty() && node.isLeaf())
      neighborWeight.push_back(m_selfLinkFlow[node.number]);
    double sumWLogW = 0.0;
    double strength = 0.0;
    for (double weight : neighborWeight) {
      sumWLogW += infomath::plogp(weight);
      strength += weight;
    }
    // h = -sum (w/s) log2 (w/s) = (plogp(s) - sum plogp(w)) / s
    double h = strength > 1e-16 ? (infomath::plogp(strength) - sumWLogW) / strength : 0.0;
    node.objectiveData.lossyEntropy = node.data.flow * h;
    node.objectiveData.lossyFlowLogFlow = infomath::plogp(node.data.flow);
    root.objectiveData.lossyEntropy += node.objectiveData.lossyEntropy;
    root.objectiveData.lossyFlowLogFlow += node.objectiveData.lossyFlowLogFlow;
  }
}

void LossyMapEquation::initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
{
  Base::initPartition(nodes, moduleFlowData);

  // Rebuild per-module aggregates; at this point each active node is its own
  // module and node->index is its module id.
  m_modules.clear();
  m_modules.reserve(nodes.size());
  m_sumCorrection = 0.0;
  m_sumNoiseLoss = 0.0;
  m_sumNoiseEntropy = 0.0;

  for (const InfoNode* node : nodes) {
    m_modules.push_back(moduleTerms(node->data.flow, node->objectiveData.lossyFlowLogFlow, node->objectiveData.lossyEntropy));
    addToSums(m_modules.back(), 1.0);
  }
}

// ===================================================
// Codelength
// ===================================================

LossyMapEquation::LossyTerms LossyMapEquation::moduleTerms(double moduleFlow, double flowLogFlow, double entropy) const
{
  LossyTerms terms;
  terms.flowLogFlow = flowLogFlow;
  terms.entropy = entropy;
  terms.plogpFlow = infomath::plogp(moduleFlow);
  terms.correction = calcCorrection(terms.plogpFlow, flowLogFlow, entropy);
  return terms;
}

void LossyMapEquation::addToSums(const LossyTerms& module, double sign)
{
  if (module.correction > 0.0) {
    m_sumCorrection += sign * module.correction;
    m_sumNoiseLoss += sign * (module.plogpFlow - module.flowLogFlow);
    m_sumNoiseEntropy += sign * module.entropy;
  }
}

void LossyMapEquation::collectNoiseModules(const std::vector<ModuleFlowData>& moduleFlowData,
                                           const std::vector<unsigned int>& moduleMembers,
                                           std::vector<unsigned int>& noiseModules) const
{
  constexpr unsigned int maxCount = 4;
  noiseModules.clear();
  const auto numModules = static_cast<unsigned int>(std::min(moduleMembers.size(), m_modules.size()));
  for (unsigned int i = 0; i < numModules; ++i) {
    if (moduleMembers[i] != 0 && m_modules[i].correction > 0.0)
      noiseModules.push_back(i);
  }
  if (noiseModules.size() > maxCount) {
    std::partial_sort(noiseModules.begin(), noiseModules.begin() + maxCount, noiseModules.end(), [&](unsigned int a, unsigned int b) { return moduleFlowData[a].flow > moduleFlowData[b].flow; });
    noiseModules.resize(maxCount);
  }
}

double LossyMapEquation::noiseRank(const InfoNode& node) const
{
  if (!(node.data.flow > 0.0))
    return -std::numeric_limits<double>::infinity();
  return (-node.objectiveData.lossyFlowLogFlow - m_lambda * node.objectiveData.lossyEntropy) / node.data.flow;
}

double LossyMapEquation::calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const
{
  double L = Base::calcCodelengthOnModuleOfLeafNodes(parent);

  // The one-level baseline (the whole network as a single module) is the lossless
  // map-equation code length L_1 = H(p_alpha): a fixed, lambda-independent upper
  // reference. Capture it before any noise correction so reporting and relative
  // savings use L_1 rather than the lambda-dependent corrected one-module objective
  // (which still drives the optimizer via m_oneLevelCodelength). Only the root whose
  // children are the leaf nodes equals L_1, and a root of modules does not get here.
  if (parent.isRoot())
    m_oneLevelLossless = L;

  // Corrections apply to modules that own a visit codebook, which are the ones that hold
  // the leaf nodes. A module of modules has an index codebook, with nothing to anonymize.
  // Subtract this module's correction, computed from leaf sums carried by the children.
  double flowLogFlow = 0.0;
  double entropy = 0.0;
  for (const auto& node : parent) {
    flowLogFlow += node.objectiveData.lossyFlowLogFlow;
    entropy += node.objectiveData.lossyEntropy;
  }
  return L - calcCorrection(infomath::plogp(parent.data.flow), flowLogFlow, entropy);
}

INFOMAP_HOT OldSideTerms LossyMapEquation::hoistOldSide(InfoNode& current, DeltaFlow& oldModuleDelta, std::vector<ModuleFlowData>& moduleFlowData)
{
  OldSideTerms oldSide = Base::hoistOldSide(current, oldModuleDelta, moduleFlowData);
  const LossyTerms& oldModule = m_modules[oldModuleDelta.module];
  oldSide.ownTerm = calcCorrection(infomath::plogp(moduleFlowData[oldModuleDelta.module].flow - current.data.flow), oldModule.flowLogFlow - current.objectiveData.lossyFlowLogFlow, oldModule.entropy - current.objectiveData.lossyEntropy);
  oldSide.ownNodeTerm = current.objectiveData.lossyFlowLogFlow + m_lambda * current.objectiveData.lossyEntropy;
  return oldSide;
}

INFOMAP_HOT double LossyMapEquation::getDeltaCodelengthOnMovingNode(InfoNode& current,
                                                                    DeltaFlow& oldModuleDelta,
                                                                    const OldSideTerms& oldSide,
                                                                    DeltaFlow& newModuleDelta,
                                                                    std::vector<ModuleFlowData>& moduleFlowData,
                                                                    std::vector<unsigned int>& moduleMembers)
{
  double deltaL = Base::getDeltaCodelengthOnMovingNode(current, oldModuleDelta, oldSide, newModuleDelta, moduleFlowData, moduleMembers);

  if (oldModuleDelta.module == newModuleDelta.module)
    return deltaL;

  const LossyTerms& newModule = m_modules[newModuleDelta.module];
  const double newFlow = moduleFlowData[newModuleDelta.module].flow + current.data.flow;
  const double corrBefore = m_modules[oldModuleDelta.module].correction + newModule.correction;
  const double corrAfter = oldSide.ownTerm + calcCorrection(infomath::plogp(newFlow), newModule.flowLogFlow + current.objectiveData.lossyFlowLogFlow, newModule.entropy + current.objectiveData.lossyEntropy);

  // J = L_full - sum of corrections, so a correction increase lowers the objective.
  return deltaL - (corrAfter - corrBefore);
}

// ===================================================
// Consolidation
// ===================================================

void LossyMapEquation::updateCodelengthOnMovingNode(InfoNode& current,
                                                    DeltaFlow& oldModuleDelta,
                                                    DeltaFlow& newModuleDelta,
                                                    std::vector<ModuleFlowData>& moduleFlowData,
                                                    std::vector<unsigned int>& moduleMembers)
{
  const unsigned int oldM = oldModuleDelta.module;
  const unsigned int newM = newModuleDelta.module;

  addToSums(m_modules[oldM], -1.0);
  if (newM != oldM)
    addToSums(m_modules[newM], -1.0);

  Base::updateCodelengthOnMovingNode(current, oldModuleDelta, newModuleDelta, moduleFlowData, moduleMembers);

  m_modules[oldM].flowLogFlow -= current.objectiveData.lossyFlowLogFlow;
  m_modules[oldM].entropy -= current.objectiveData.lossyEntropy;
  m_modules[newM].flowLogFlow += current.objectiveData.lossyFlowLogFlow;
  m_modules[newM].entropy += current.objectiveData.lossyEntropy;
  for (const unsigned int m : { oldM, newM })
    m_modules[m] = moduleTerms(moduleFlowData[m].flow, m_modules[m].flowLogFlow, m_modules[m].entropy);

  addToSums(m_modules[oldM], 1.0);
  if (newM != oldM)
    addToSums(m_modules[newM], 1.0);
}

void LossyMapEquation::consolidateModules(std::vector<InfoNode*>& modules)
{
  // Carry the leaf sums onto the new module nodes so the next aggregation level
  // and calcCodelength see them.
  for (unsigned int i = 0; i < modules.size(); ++i) {
    if (modules[i] == nullptr)
      continue;
    modules[i]->objectiveData.lossyEntropy = m_modules[i].entropy;
    modules[i]->objectiveData.lossyFlowLogFlow = m_modules[i].flowLogFlow;
  }
}

} // namespace infomap

#endif // INFOMAP_FEATURE_LOSSY_MAP_EQUATION
