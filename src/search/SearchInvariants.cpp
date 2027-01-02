/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "SearchInvariants.h"
#include "PartitionTree.h"
#include "SearchObserver.h"
#include "../config/Config.h"
#include "../core/InfoNode.h"
#include "../utils/InfomapError.h"
#include "../utils/format.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace infomap {

#if INFOMAP_CHECK_INVARIANTS
namespace {
  // An oracle for debug, sanitizer and fuzz builds. Each check holds for any correct
  // flow and tree, whatever the objective:
  // - the walker is somewhere, so the leaf flow sums to 1 in the main instance -- unless the flow
  //   step says otherwise and warns: a link-free network has no flow, and neither an unconverged
  //   power iteration nor --skip-adjust-bipartite-flow is normalised (PartitionTree::flowSumsToOne());
  // - flow, enter flow and exit flow are finite rates, so none is NaN, infinite or negative;
  // - a module's flow is the flow of its children;
  // - a step that leaves a child of a module either enters a sibling or leaves the module, and a
  //   step that enters a child comes from a sibling or from outside, so the children's exit flow
  //   less the module's exit equals their enter flow less the module's enter;
  // - with undirected flow and nothing recorded but links, every node is entered as often as it
  //   is exited.
  // The balance is not checked at the root of a sub-instance, whose enter and exit flow belong
  // to the module it partitions.
  class FlowInvariants {
  public:
    FlowInvariants(const PartitionTree& tree, const char* phase)
        : m_tree(tree),
          m_phase(phase),
          m_rateScale(tree.rateScale()),
          m_flowScale(tree.isWholeNetwork() ? 1.0 : tree.rateScale()),
          m_undirectedBalance(tree.config().isUndirectedClustering() && !tree.config().recordsTeleportation())
    {
    }

    void check()
    {
      checkTree(m_tree.root(), 0);
      if (m_tree.isWholeNetwork() && m_tree.flowSumsToOne() && std::abs(m_sumLeafFlow - 1.0) > tolerance)
        fail(fmt::format(FMT_STRING("the leaf flow sums to {:.12g}, not 1"), m_sumLeafFlow));
    }

  private:
    // Far above the rounding of a sum of flows, far below any real error. Flow is at most 1, but
    // enter and exit flow scale with the Markov time and are built by adding and subtracting rates
    // of that size, so their tolerance scales with it and with the rates compared. A search
    // above modules has the modules as its nodes and their enter flow as the flow of a node, so
    // in a sub-partition the flow of a node gets the tolerance of a rate.
    static constexpr double tolerance = 1e-9;

    double rateTolerance(double a, double b) const { return tolerance * std::max({ m_rateScale, std::abs(a), std::abs(b) }); }

    [[noreturn]] void fail(const std::string& what) const
    {
      throw InfomapError(ExitCode::InternalError,
                         fmt::format(FMT_STRING("Flow invariant violated after {}{}: {}. This is a bug in Infomap."),
                                     m_phase,
                                     m_tree.isWholeNetwork() ? "" : " in a sub-partition",
                                     what));
    }

    void checkTree(const InfoNode& node, unsigned int depth)
    {
      checkNode(node, depth);
      if (node.isLeaf()) {
        m_sumLeafFlow += node.data.flow;
        return;
      }
      for (const InfoNode& child : node)
        checkTree(child, depth + 1);
      checkSumOfChildren(node, depth);
    }

    void checkNode(const InfoNode& node, unsigned int depth) const
    {
      const auto& data = node.data;
      if (!std::isfinite(data.flow) || !std::isfinite(data.enterFlow) || !std::isfinite(data.exitFlow))
        fail(fmt::format(FMT_STRING("non-finite flow on a node at depth {}: flow {:g}, enter flow {:g}, exit flow {:g}"), depth, data.flow, data.enterFlow, data.exitFlow));
      // Worded like the run's own negative-flow guards, which only look at the finished tree, so a
      // run they would refuse fails with the same message whichever check sees it first.
      const char* negative = data.flow < -tolerance * m_flowScale ? "flow" : data.enterFlow < -tolerance * m_rateScale ? "enter flow"
          : data.exitFlow < -tolerance * m_rateScale                                                                   ? "exit flow"
                                                                                                                       : nullptr;
      if (negative != nullptr) {
        const auto where = node.isLeaf() ? fmt::format(FMT_STRING("node {}"), m_tree.leafIds().stateId(node.number)) : fmt::format(FMT_STRING("a module at depth {} with {} children"), depth, node.childDegree());
        fail(fmt::format(FMT_STRING("Negative {} on {}: flow {:g}, enter flow {:g}, exit flow {:g}"), negative, where, data.flow, data.enterFlow, data.exitFlow));
      }
      if (m_undirectedBalance && std::abs(data.enterFlow - data.exitFlow) > rateTolerance(data.enterFlow, data.exitFlow))
        fail(fmt::format(FMT_STRING("undirected flow enters a node at depth {} at rate {:.12g} but exits it at {:.12g}"), depth, data.enterFlow, data.exitFlow));
    }

    void checkSumOfChildren(const InfoNode& node, unsigned int depth) const
    {
      const auto& data = node.data;
      double sumFlow = 0.0;
      double sumEnter = 0.0;
      double sumExit = 0.0;
      for (const InfoNode& child : node) {
        sumFlow += child.data.flow;
        sumEnter += child.data.enterFlow;
        sumExit += child.data.exitFlow;
      }
      if (std::abs(data.flow - sumFlow) > tolerance * m_flowScale)
        fail(fmt::format(FMT_STRING("a module at depth {} has flow {:.12g} but its {} children sum to {:.12g}"), depth, data.flow, node.childDegree(), sumFlow));
      if (depth > 0 || m_tree.isWholeNetwork()) {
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
    }

    const PartitionTree& m_tree;
    const char* m_phase;
    double m_rateScale;
    double m_flowScale;
    bool m_undirectedBalance;
    double m_sumLeafFlow = 0.0;
  };
} // namespace

void checkInvariants(const PartitionTree& tree, const char* phase)
{
  FlowInvariants(tree, phase).check();
}

void checkCodelength(const PartitionTree& tree, double tracked, double priced, const char* phase)
{
  // Like checkMoveDelta: the tracked value is a difference of running plogp sums, whose
  // rounding scales with the codelength and, through the enter and exit flow, with the Markov time.
  constexpr double tolerance = 1e-9;
  const double scale = std::max({ 1.0, std::abs(tracked), std::abs(priced), tree.rateScale() });
  if (std::abs(tracked - priced) > tolerance * scale)
    throw InfomapError(ExitCode::InternalError,
                       fmt::format(FMT_STRING("Codelength invariant violated after {}{}: the search has {:.12g} bits, "
                                              "the tree it ended on {:.12g}. This is a bug in Infomap."),
                                   phase,
                                   tree.isWholeNetwork() ? "" : " in a sub-partition",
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
void checkPartitionCodelength(const PartitionTree& tree)
{
  // A hard partition searches the hard modules as leaves, so its codelength leaves out
  // their own codebooks, which the tree under the root still has.
  if (tree.haveHardPartition())
    return;
  // A trial after a restored tree starts from the terms of the module network
  if (tree.isWholeNetwork() && !tree.objectiveTermsAreForLeafNetwork())
    return;
  double priced = tree.calcCodelength(tree.root()) + tree.calcTreeCodelengthCost(tree.numTopModules());
  for (const InfoNode& module : tree.root())
    priced += tree.calcCodelength(module);
  checkCodelength(tree, tree.objective().getCodelength(), priced, "the two-level partition");
}

void observeStart(const PartitionTree& tree)
{
  if (SearchObserver* observer = SearchObserver::current())
    observer->startedFromNetwork(tree);
}

void observeStartWithin(const PartitionTree& tree, const InfoNode& parent, bool nodesAreModules, bool onlyLinked)
{
  if (SearchObserver* observer = SearchObserver::current())
    observer->startedWithin(tree, parent, nodesAreModules, onlyLinked);
}

void observeTree(const PartitionTree& tree, double codelength, const char* phase)
{
  if (SearchObserver* observer = SearchObserver::current())
    observer->pricedTree(tree, codelength, phase);
}

void observeCodebook(const PartitionTree& tree, const InfoNode& module, double codelength, const char* phase)
{
  if (SearchObserver* observer = SearchObserver::current())
    observer->pricedCodebook(tree, module, codelength, phase);
}

#endif

} // namespace infomap
