/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarBoundaryFlow.h"
#include "ColumnarIds.h"
#include "../../utils/Range.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <numeric>

namespace infomap {

namespace {

  double sum(Range<const double*> values) { return std::accumulate(values.begin(), values.end(), 0.0); }

  // The outgoing links of each group, in the order their targets first appear among its units
  void gatherLinks(const ColumnarLevel& base, const IdVector<int>& group, const Groups& unitsOf, ColumnarLevel& groups)
  {
    const int numGroups = unitsOf.size();
    groups.outStart.assign(numGroups + 1, 0);
    groups.outTarget.clear();
    groups.outFlow.clear();
    IdVector<int> linkTo(numGroups, -1); // The link of the source at hand to each group
    for (int source = 0; source < numGroups; ++source) {
      for (const int unit : unitsOf[source]) {
        for (const auto k : rowPositions(base.outStart, unit)) {
          const int target = group[base.outTarget[k]];
          if (target == source)
            continue;
          if (linkTo[target] < 0) {
            linkTo[target] = static_cast<int>(groups.outTarget.size());
            groups.outTarget.push_back(target);
            groups.outFlow.push_back(0.0);
          }
          groups.outFlow[linkTo[target]] += base.outFlow[k];
        }
      }
      groups.outStart[source + 1] = static_cast<int>(groups.outTarget.size());
      for (const int target : rowOf(groups.outTarget, groups.outStart, source))
        linkTo[target] = -1;
    }
  }

  // The layers of each group with their teleportation, in the order they first appear
  void gatherLayers(const ColumnarLevel& base, const Groups& unitsOf, int numLayers, ColumnarLevel& groups)
  {
    groups.layerStart.clear();
    groups.layerId.clear();
    groups.layerTeleFlow.clear();
    groups.layerTeleWeight.clear();
    if (base.layerStart.empty())
      return;

    const int numGroups = unitsOf.size();
    groups.layerStart.assign(numGroups + 1, 0);
    groups.layerId.reserve(base.layerId.size());
    groups.layerTeleFlow.reserve(base.layerId.size());
    groups.layerTeleWeight.reserve(base.layerId.size());
    IdVector<int> placeOf(numLayers, -1); // The place of each layer of the group at hand
    for (int g = 0; g < numGroups; ++g) {
      for (const int unit : unitsOf[g]) {
        for (const auto k : rowPositions(base.layerStart, unit)) {
          int& place = placeOf[base.layerId[k]];
          if (place < 0) {
            place = static_cast<int>(groups.layerId.size());
            groups.layerId.push_back(base.layerId[k]);
            groups.layerTeleFlow.push_back(0.0);
            groups.layerTeleWeight.push_back(0.0);
          }
          groups.layerTeleFlow[place] += base.layerTeleFlow[k];
          groups.layerTeleWeight[place] += base.layerTeleWeight[k];
        }
      }
      groups.layerStart[g + 1] = static_cast<int>(groups.layerId.size());
      for (const int layer : rowOf(groups.layerId, groups.layerStart, g))
        placeOf[layer] = -1;
    }
  }

  // The sum over each group of what its units have
  IdVector<double> sumOfEach(const IdVector<double>& values, const IdVector<int>& group, int numGroups)
  {
    IdVector<double> sums(numGroups, 0.0);
    for (std::size_t unit = 0; unit < values.size(); ++unit)
      sums[group[unit]] += values[unit];
    return sums;
  }

  // The outgoing links between the units that have a local id, each unit's in the order of `base`
  void sliceLinks(const ColumnarLevel& base, const IdVector<int>& units, const IdVector<int>& localId, ColumnarLevel& part)
  {
    part.outStart.reserve(units.size() + 1);
    part.outStart.push_back(0);
    for (const int unit : units) {
      for (const auto k : rowPositions(base.outStart, unit)) {
        const int target = localId[base.outTarget[k]];
        if (target < 0)
          continue;
        part.outTarget.push_back(target);
        part.outFlow.push_back(base.outFlow[k]);
      }
      part.outStart.push_back(static_cast<int>(part.outTarget.size()));
    }
  }

  void sliceLayers(const ColumnarLevel& base, const IdVector<int>& units, ColumnarLevel& part)
  {
    if (base.layerStart.empty())
      return;
    part.layerStart.reserve(units.size() + 1);
    part.layerStart.push_back(0);
    for (const int unit : units) {
      for (const auto k : rowPositions(base.layerStart, unit)) {
        part.layerId.push_back(base.layerId[k]);
        part.layerTeleFlow.push_back(base.layerTeleFlow[k]);
        part.layerTeleWeight.push_back(base.layerTeleWeight[k]);
      }
      part.layerStart.push_back(static_cast<int>(part.layerId.size()));
    }
  }

} // namespace

ColumnarBoundaryFlow ColumnarBoundaryFlow::forLeaves(const ColumnarLevel& leaves, bool undirected, bool recordsTeleportation)
{
  ColumnarBoundaryFlow flow;
  flow.m_undirected = undirected;
  flow.m_kind = recordsTeleportation ? TeleportKind::global : TeleportKind::none;
  flow.m_totalTeleFlow = std::accumulate(leaves.teleFlow.begin(), leaves.teleFlow.end(), 0.0);
  if (!leaves.layerStart.empty()) {
    flow.m_kind = TeleportKind::layered;
    const auto lastLayer = std::max_element(leaves.layerId.begin(), leaves.layerId.end());
    const int numLayers = lastLayer == leaves.layerId.end() ? 0 : *lastLayer + 1;
    flow.m_layerTeleFlow = sumOfEach(leaves.layerTeleFlow, leaves.layerId, numLayers);
    flow.m_layerTeleWeight = sumOfEach(leaves.layerTeleWeight, leaves.layerId, numLayers);
  }
  return flow;
}

ColumnarLevel ColumnarBoundaryFlow::aggregate(const ColumnarLevel& base, const IdVector<int>& group, int numGroups, UnitFlow unitFlow) const
{
  ColumnarLevel groups;
  groups.n = numGroups;
  groups.flow = sumOfEach(unitFlow == UnitFlow::enters ? base.enter : base.flow, group, numGroups);
  groups.teleFlow = sumOfEach(base.teleFlow, group, numGroups);
  groups.teleWeight = sumOfEach(base.teleWeight, group, numGroups);
  aggregateLinksAndLayers(base, group, numGroups, groups);
  setLinkRates(groups);
  addTeleportRates(groups);
  return groups;
}

void ColumnarBoundaryFlow::aggregateLinksAndLayers(const ColumnarLevel& base, const IdVector<int>& group, int numGroups, ColumnarLevel& groups) const
{
  assert(static_cast<int>(group.size()) == base.n);
  const Groups unitsOf(group, numGroups);
  gatherLinks(base, group, unitsOf, groups);
  groups.fillIncomingLinks();
  gatherLayers(base, unitsOf, numLayers(), groups);
}

void ColumnarBoundaryFlow::setLinkRates(ColumnarLevel& groups) const
{
  groups.enter.resize(groups.n);
  groups.exit.resize(groups.n);
  for (int g = 0; g < groups.n; ++g) {
    groups.exit[g] = sum(rowOf(groups.outFlow, groups.outStart, g));
    groups.enter[g] = sum(rowOf(groups.inFlow, groups.inStart, g));
    // Half of the flow of an undirected link goes each way
    if (m_undirected)
      groups.exit[g] = groups.enter[g] = (groups.exit[g] + groups.enter[g]) / 2.0;
  }
}

// The flow that teleports from a group and lands outside it, and that which teleports from outside
// it and lands in it
void ColumnarBoundaryFlow::addTeleportRates(ColumnarLevel& groups) const
{
  if (m_kind == TeleportKind::global) {
    for (int g = 0; g < groups.n; ++g) {
      const double entering = (m_totalTeleFlow - groups.teleFlow[g]) * groups.teleWeight[g];
      const double exiting = groups.teleFlow[g] * (1.0 - groups.teleWeight[g]);
      groups.enter[g] += entering;
      groups.exit[g] += exiting;
    }
  } else if (m_kind == TeleportKind::layered && !groups.layerStart.empty()) {
    for (int g = 0; g < groups.n; ++g) {
      for (const auto k : rowPositions(groups.layerStart, g)) {
        const int layer = groups.layerId[k];
        const double entering = (m_layerTeleFlow[layer] - groups.layerTeleFlow[k]) * groups.layerTeleWeight[k];
        const double exiting = groups.layerTeleFlow[k] * (m_layerTeleWeight[layer] - groups.layerTeleWeight[k]);
        groups.enter[g] += entering;
        groups.exit[g] += exiting;
      }
    }
  }
}

ColumnarLevel ColumnarBoundaryFlow::slice(const ColumnarLevel& base, const IdVector<int>& units, UnitFlow unitFlow, IdVector<int>& localId)
{
  ColumnarLevel part;
  part.n = static_cast<int>(units.size());
  part.flow = valuesAt(unitFlow == UnitFlow::enters ? base.enter : base.flow, units);
  part.enter = valuesAt(base.enter, units);
  part.exit = valuesAt(base.exit, units);
  part.teleFlow = base.teleFlow.empty() ? IdVector<double>(part.n, 0.0) : valuesAt(base.teleFlow, units);
  part.teleWeight = base.teleWeight.empty() ? IdVector<double>(part.n, 0.0) : valuesAt(base.teleWeight, units);

  for (int j = 0; j < part.n; ++j)
    localId[units[j]] = j;
  sliceLinks(base, units, localId, part);
  for (const int unit : units)
    localId[unit] = -1;
  part.fillIncomingLinks();
  sliceLayers(base, units, part);
  return part;
}

} // namespace infomap
