/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARLEVEL_H_
#define COLUMNARLEVEL_H_

#include "IdVector.h"

#include <cstddef>
#include <numeric>

namespace infomap {

/**
 * One aggregation level of the columnar search: unit flow/enter/exit plus the
 * out and in adjacency as CSR (units = leaves at level 0, then modules, ...).
 * teleFlow/teleWeight are the per-unit recorded-teleportation aggregates (0 for
 * the base flow model); they sum under aggregation like flow.
 *
 * enter / exit are the unit's TOTAL boundary rates -- the rates the map equation
 * charges: link flow crossing the boundary plus, under recorded teleportation,
 * the teleport enter (T - teleFlow) * teleWeight and exit teleFlow * (1 - teleWeight)
 * (T = the global teleport flow), as FlowCalculator stores them for leaves and as
 * the object-oriented core aggregates them. The teleport part is not additive over
 * members, so a merge or move subtracts the teleport flow between the parts
 * exactly where it subtracts their link flow (ColumnarBoundaryFlow::TeleportSums);
 * only ColumnarBoundaryFlow::aggregate evaluates the closed form. Leaving that
 * subtraction out double-counts teleportation in every module rate.
 *
 * Under the regularized multilayer prior the walker teleports within its
 * own layer, so the teleport aggregates are per layer instead: unit i's layers
 * are layerId[layerStart[i] .. layerStart[i + 1]) (compact ids) with
 * that layer's summed teleport flow / weight in layerTeleFlow / layerTeleWeight
 * -- one entry per leaf. All four are empty unless the flow model is layered
 * (ColumnarBoundaryFlow::layered()), and teleFlow then carries nothing (0).
 *
 * The leaf level is by far the largest object in a run (24 B per link: target +
 * flow in each direction), so it is passed around by reference and borrowed
 * rather than copied wherever its owner outlives the reader — see
 * ColumnarTwoLevel::buildFromBorrowedLevel and leaf0()/lvl().
 */
struct ColumnarLevel {
  int n = 0;
  IdVector<double> flow, enter, exit;
  IdVector<double> teleFlow, teleWeight;
  IdVector<int> layerStart, layerId;
  IdVector<double> layerTeleFlow, layerTeleWeight;
  IdVector<int> outStart, outTarget;
  IdVector<double> outFlow;
  IdVector<int> inStart, inTarget;
  IdVector<double> inFlow;

  // Fills the incoming links from the outgoing ones: unit v's row has the units
  // that link to v, in unit order. Both sides end up without spare capacity, also
  // where the outgoing links were appended one by one, since levels are kept.
  void fillIncomingLinks()
  {
    outTarget.shrink_to_fit();
    outFlow.shrink_to_fit();
    const std::size_t numUnits = outStart.size() - 1;
    inStart.assign(numUnits + 1, 0);
    for (const int v : outTarget)
      ++inStart[v + 1];
    std::partial_sum(inStart.begin(), inStart.end(), inStart.begin());
    inTarget.assign(outTarget.size(), 0);
    inFlow.assign(outTarget.size(), 0.0);
    IdVector<int> next(inStart.begin(), inStart.end() - 1);
    for (std::size_t u = 0; u < numUnits; ++u)
      for (const auto k : rowPositions(outStart, u)) {
        const int at = next[outTarget[k]]++;
        inTarget[at] = static_cast<int>(u);
        inFlow[at] = outFlow[k];
      }
  }
};

} // namespace infomap

#endif // COLUMNARLEVEL_H_
