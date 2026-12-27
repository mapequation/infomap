/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PartitionSearch.h"
#include "../core/InfoNode.h"
#include "../io/InfomapError.h"
#include "../utils/format.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

namespace infomap {

#if INFOMAP_CHECK_INVARIANTS
// An oracle for debug, sanitizer and fuzz builds. Each check holds for any correct
// flow and tree, whatever the objective:
// - the walker is somewhere, so the leaf flow sums to 1 in the main instance -- unless the flow
//   step says otherwise and warns: a link-free network has no flow, and neither an unconverged
//   power iteration nor --skip-adjust-bipartite-flow is normalised (m_flowSumsToOne);
// - flow, enter flow and exit flow are finite rates, so none is NaN, infinite or negative;
// - a module's flow is the flow of its children;
// - a step that leaves a child of a module either enters a sibling or leaves the module, and a
//   step that enters a child comes from a sibling or from outside, so the children's exit flow
//   less the module's exit equals their enter flow less the module's enter;
// - with undirected flow and nothing recorded but links, every node is entered as often as it
//   is exited.
// The balance is not checked at the root of a sub-instance, whose enter and exit flow belong
// to the module it partitions.
void PartitionSearch::checkInvariants(const InfoNode& root, const char* phase) const
{
  // Far above the rounding of a sum of flows, far below any real error. Flow is at most 1, but
  // enter and exit flow scale with the Markov time and are built by adding and subtracting rates
  // of that size, so their tolerance scales with it and with the rates compared.
  constexpr double tolerance = 1e-9;
  const double rateScale = this->rateScale();
  const auto rateTolerance = [rateScale](double a, double b) { return tolerance * std::max({ rateScale, std::abs(a), std::abs(b) }); };
  const bool undirectedBalance = m_config.isUndirectedClustering() && !m_config.recordsTeleportation();

  const auto fail = [this, phase](const std::string& what) {
    throw InfomapError(ExitCode::InternalError,
                       fmt::format(FMT_STRING("Flow invariant violated after {}{}: {}. This is a bug in Infomap."),
                                   phase,
                                   isMainSearch() ? "" : " in a sub-partition",
                                   what));
  };

  double sumLeafFlow = 0.0;
  const std::function<void(const InfoNode&, unsigned int)> check = [&](const InfoNode& node, unsigned int depth) {
    const auto& data = node.data;
    if (!std::isfinite(data.flow) || !std::isfinite(data.enterFlow) || !std::isfinite(data.exitFlow))
      fail(fmt::format(FMT_STRING("non-finite flow on a node at depth {}: flow {:g}, enter flow {:g}, exit flow {:g}"), depth, data.flow, data.enterFlow, data.exitFlow));
    // Worded like the run's own negative-flow guards, which only look at the finished tree, so a
    // run they would refuse fails with the same message whichever check sees it first.
    const char* negative = data.flow < -tolerance ? "flow" : data.enterFlow < -tolerance * rateScale ? "enter flow"
        : data.exitFlow < -tolerance * rateScale                                                     ? "exit flow"
                                                                                                     : nullptr;
    if (negative != nullptr) {
      const auto where = node.isLeaf() ? fmt::format(FMT_STRING("node {}"), node.stateId) : fmt::format(FMT_STRING("a module at depth {} with {} children"), depth, node.childDegree());
      fail(fmt::format(FMT_STRING("Negative {} on {}: flow {:g}, enter flow {:g}, exit flow {:g}"), negative, where, data.flow, data.enterFlow, data.exitFlow));
    }
    if (undirectedBalance && std::abs(data.enterFlow - data.exitFlow) > rateTolerance(data.enterFlow, data.exitFlow))
      fail(fmt::format(FMT_STRING("undirected flow enters a node at depth {} at rate {:.12g} but exits it at {:.12g}"), depth, data.enterFlow, data.exitFlow));
    if (node.isLeaf()) {
      sumLeafFlow += data.flow;
      return;
    }
    double sumFlow = 0.0;
    double sumEnter = 0.0;
    double sumExit = 0.0;
    for (const InfoNode& child : node) {
      check(child, depth + 1);
      sumFlow += child.data.flow;
      sumEnter += child.data.enterFlow;
      sumExit += child.data.exitFlow;
    }
    if (std::abs(data.flow - sumFlow) > tolerance)
      fail(fmt::format(FMT_STRING("a module at depth {} has flow {:.12g} but its {} children sum to {:.12g}"), depth, data.flow, node.childDegree(), sumFlow));
    if (depth > 0 || isMainSearch()) {
      const double imbalance = (sumExit - data.exitFlow) - (sumEnter - data.enterFlow);
      if (std::abs(imbalance) > rateTolerance(sumExit + data.enterFlow, sumEnter + data.exitFlow))
        fail(fmt::format(FMT_STRING("enter and exit flow do not balance at a module at depth {} with {} children: "
                                    "children exit {:.12g} and enter {:.12g}, module exit {:.12g} and enter {:.12g}"),
                         depth,
                         node.childDegree(),
                         sumExit,
                         sumEnter,
                         data.exitFlow,
                         data.enterFlow));
    }
  };
  check(root, 0);

  if (isMainSearch() && m_flowSumsToOne && std::abs(sumLeafFlow - 1.0) > tolerance)
    fail(fmt::format(FMT_STRING("the leaf flow sums to {:.12g}, not 1"), sumLeafFlow));
}

void PartitionSearch::checkCodelength(double tracked, double priced, const char* phase) const
{
  // Like checkMoveDelta: the tracked value is a difference of running plogp sums, whose
  // rounding scales with the codelength and, through the enter and exit flow, with the Markov time.
  constexpr double tolerance = 1e-9;
  const double scale = std::max({ 1.0, std::abs(tracked), std::abs(priced), rateScale() });
  if (std::abs(tracked - priced) > tolerance * scale)
    throw InfomapError(ExitCode::InternalError,
                       fmt::format(FMT_STRING("Codelength invariant violated after {}{}: the search has {:.12g} bits, "
                                              "the tree it ended on {:.12g}. This is a bug in Infomap."),
                                   phase,
                                   isMainSearch() ? "" : " in a sub-partition",
                                   tracked,
                                   priced));
}

// The objective tracks the codelength through running sums of its terms, and the search
// compares that value: against the one-level codelength here, and, in a sub-partition,
// through the sub-search's codelength against the module's own term in recursivePartition.
// Every reported codelength is instead priced again node by node on the tree, so a fault in
// the running terms steers those decisions without showing in any result. Hence the
// two must agree on the two-level tree the search ended on. The root's term is the index
// codebook. In a sub-partition it has the module's exit codeword, as the module's own term
// does in the parent tree, so the two price that codeword alike.
void PartitionSearch::checkPartitionCodelength() const
{
  // A hard partition searches the hard modules as leaves, so its codelength leaves out
  // their own codebooks, which the tree under the root still has.
  if (haveHardPartition())
    return;
  // Known gaps, each skipped until its fix:
  // - a sub-search of a memory network has no exit codeword in its index codebook;
  // - an entropy-corrected sub- or super-search charges the parameters of the whole network;
  // - a trial after a restored tree starts from the module network's terms.
  if (!isMainSearch() && (m_config.haveMemory() || m_config.entropyBiasCorrection))
    return;
  if (isMainSearch() && !m_objectiveTermsAreForLeafNetwork)
    return;
  double priced = calcCodelength(m_root) + calcTreeCodelengthCost(numTopModules());
  for (const InfoNode& module : m_root)
    priced += calcCodelength(module);
  checkCodelength(getCodelength(), priced, "the two-level partition");
}

void PartitionSearch::failMoveDelta(const char* where, double predictedDelta, double actualDelta) const
{
  throw InfomapError(ExitCode::InternalError,
                     fmt::format(FMT_STRING("Move invariant violated in {}{}: the move was chosen on a codelength change of {:.12g} "
                                            "but changed the codelength by {:.12g}. This is a bug in Infomap."),
                                 where,
                                 isMainSearch() ? "" : " in a sub-partition",
                                 predictedDelta,
                                 actualDelta));
}
#endif

} // namespace infomap
