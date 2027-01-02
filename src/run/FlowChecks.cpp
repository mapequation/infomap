/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FlowChecks.h"
#include "../core/FlowData.h"
#include "../core/InfoNode.h"
#include "../core/LeafIds.h"
#include "../config/Config.h"
#include "../flow/NetworkFlow.h"
#include "../utils/InfomapError.h"
#include "../network/Network.h"
#include "../utils/Console.h"
#include "../utils/format.h"

#include <cmath>
#include <numeric>

namespace infomap {

namespace {

  // Visit rates and the rates of crossing a boundary are probabilities, and no reading of the
  // map equation makes sense of a negative one. It does not announce itself either: where the
  // negative terms cancel, the map equation charges too little for a boundary that exists.
  //
  // The bound is not zero. The flow models accumulate, so a value a few epsilons below zero is
  // rounding. The rounding of enter and exit flow grows with their scale.
  constexpr double negativeFlowTolerance = -1e-10;

  const char* negativeFlowQuantity(const NodeFlow& data, double rateScale) noexcept
  {
    if (data.flow < negativeFlowTolerance)
      return "flow";
    if (data.enterFlow < negativeFlowTolerance * rateScale)
      return "enter flow";
    if (data.exitFlow < negativeFlowTolerance * rateScale)
      return "exit flow";
    return nullptr;
  }

  void checkTotalNodeFlow(double sumNodeFlow, const Network& network)
  {
    // A network without links has no flow to distribute and no structure to find. The trivial
    // partition at zero bits is its answer, so no flow is only an error when links could carry it.
    if (std::isfinite(sumNodeFlow) && (sumNodeFlow > 0 || network.numLinks() == 0))
      return;
    throw InfomapError(ExitCode::InputError,
                       fmt::format(FMT_STRING("Degenerate flow: total flow on nodes is {:g} for a network with {} links, so no "
                                              "codelength is defined. This happens when the flow model cannot distribute flow "
                                              "over the network -- for example a directed flow model with recorded teleportation "
                                              "on a bipartite network whose links all point from the primary side to the feature side."),
                                   sumNodeFlow,
                                   network.numLinks()));
  }

  // The node flow can come from somewhere else than the walk: --use-node-weights-as-flow
  // replaces it with the node weights after the flow model has run. So the walk is checked on
  // its own: it has to take steps along links or recorded ones that teleport into some node.
  void checkWalk(const Config& config, const Network& network, const NetworkFlow& flow)
  {
    const double sumTeleportWeight = std::accumulate(flow.nodes.begin(), flow.nodes.end(), 0.0, [](double sum, const auto& node) { return sum + node.teleportWeight; });
    const bool takesSteps = flow.sumLinkFlow > 0 || (config.recordsTeleportation() && sumTeleportWeight > 0);
    if (takesSteps)
      return;
    throw InfomapError(ExitCode::InputError,
                       fmt::format(FMT_STRING("Degenerate flow: no link carries flow (the network has {} links) and no "
                                              "node is reached by teleportation, so the walk takes no steps and no "
                                              "codelength is defined. Node weights used as flow set the visit rates but "
                                              "not the steps between nodes. This happens when the flow model cannot "
                                              "distribute flow over the network -- for example a directed flow model "
                                              "with recorded teleportation on a bipartite network whose links all point "
                                              "from the primary side to the feature side, or on a network without links."),
                                   network.numLinks()));
  }

  void checkNoNegativeNodeFlow(const std::vector<InfoNode*>& leafNodes, const LeafIds& ids)
  {
    for (const auto* leafNode : leafNodes) {
      const auto& data = leafNode->data;
      // Unscaled: a leaf's enter and exit flow are sums of non-negative terms, link flow and
      // teleportation, so no large terms cancel as they do in a module's, which subtracts the
      // flow internal to it.
      const char* quantity = negativeFlowQuantity(data, 1.0);
      if (quantity == nullptr)
        continue;

      throw InfomapError(ExitCode::InternalError,
                         fmt::format(FMT_STRING("Negative {} on node {}: flow {:g}, enter flow {:g}, exit flow {:g}. "
                                                "These are probabilities, so no codelength is defined. This is a bug in the "
                                                "flow calculation for this combination of input and flow model, not something "
                                                "the input can be wrong about."),
                                     quantity,
                                     ids.stateId(leafNode->number),
                                     data.flow,
                                     data.enterFlow,
                                     data.exitFlow));
    }
  }

} // namespace

bool isFlowNormalized(const Config& config, const Network& network, const NetworkFlow& flow)
{
  const bool unconverged = flow.convergence.haveIteration && !flow.convergence.converged;
  return network.numLinks() != 0 && !config.skipAdjustBipartiteFlow && !unconverged;
}

void checkFlow(double sumNodeFlow, const std::vector<InfoNode*>& leafNodes, const LeafIds& ids, const Config& config, const Network& network, const NetworkFlow& flow)
{
  checkTotalNodeFlow(sumNodeFlow, network);

  // Without links, the teleportation steps are the whole walk if they are recorded. If they are
  // not, nothing is coded.
  const bool haveLinks = network.numLinks() != 0;
  if (haveLinks || (sumNodeFlow > 0 && config.recordsTeleportation()))
    checkWalk(config, network, flow);

  if (!haveLinks)
    return;

  checkNoNegativeNodeFlow(leafNodes, ids);

  // Not an error: --skip-adjust-bipartite-flow asks for such a flow, and the run can still be
  // interpreted.
  if (std::abs(sumNodeFlow - 1.0) > 1e-10)
    Console::warn(0, "Total flow on nodes is {:g}, not 1. The reported codelength is scaled accordingly.", sumNodeFlow);
}

// A module's enter and exit flow are not the sums of its leaves'. The optimizer maintains them
// move by move and takes out the teleportation internal to the module, which can take out too
// much even when the flow of every leaf is sound.
void checkNoNegativeModuleFlow(InfoNode& root, double rateScale)
{
  const auto modules = root.modules();
  for (auto it = modules.begin(); it != modules.end(); ++it) {
    const InfoNode& module = *it;
    const char* quantity = negativeFlowQuantity(module.data, rateScale);
    if (quantity == nullptr)
      continue;

    throw InfomapError(ExitCode::InternalError,
                       fmt::format(FMT_STRING("Negative {} on a module at depth {} with {} children: flow {:g}, "
                                              "enter flow {:g}, exit flow {:g}. These are probabilities, so no codelength "
                                              "is defined. Every leaf node's flow is sound here, so this is a bug in how "
                                              "module flow is accumulated for this combination of input and flow model."),
                                   quantity,
                                   it.depth(),
                                   module.childDegree(),
                                   module.data.flow,
                                   module.data.enterFlow,
                                   module.data.exitFlow));
  }
}

} // namespace infomap
