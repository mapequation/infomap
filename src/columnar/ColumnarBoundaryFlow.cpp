/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarBoundaryFlow.h"

#include <algorithm>
#include <numeric>

namespace infomap {

namespace {
  // Largest module x layer table TeleportSums keeps dense (cells, 16 B each);
  // beyond it the per-(module, layer) sums go to a hash.
  constexpr long long kDenseLayerCells = 1LL << 20;

  // The units of each group, in unit order: group g has units[start[g] .. start[g + 1]).
  struct Groups {
    std::vector<int> start, units;

    Groups(const std::vector<int>& assign, int n, int K)
        : start(static_cast<std::size_t>(K) + 1, 0), units(static_cast<std::size_t>(n))
    {
      for (int i = 0; i < n; ++i)
        ++start[assign[i] + 1];
      for (int g = 0; g < K; ++g)
        start[g + 1] += start[g];
      std::vector<int> next(start.begin(), start.end() - 1);
      for (int i = 0; i < n; ++i)
        units[next[assign[i]]++] = i;
    }

    int size() const { return static_cast<int>(start.size()) - 1; }
  };

  // The outgoing links between groups: group g's row sums its units' flow to each
  // other group, in the order these first appear.
  void gatherLinks(const ColumnarLevel& base, const std::vector<int>& assign, const Groups& groups, ColumnarLevel& out)
  {
    const int K = groups.size();
    out.outStart.assign(static_cast<std::size_t>(K) + 1, 0);
    out.outTarget.clear();
    out.outFlow.clear();
    std::vector<int> place(static_cast<std::size_t>(K), -1); // of each group in the current row
    for (int g = 0; g < K; ++g) {
      for (int j = groups.start[g]; j < groups.start[g + 1]; ++j) {
        const int i = groups.units[j];
        for (int k = base.outStart[i]; k < base.outStart[i + 1]; ++k) {
          const int other = assign[base.outTarget[k]];
          if (other == g)
            continue;
          if (place[other] < 0) {
            place[other] = static_cast<int>(out.outTarget.size());
            out.outTarget.push_back(other);
            out.outFlow.push_back(0.0);
          }
          out.outFlow[place[other]] += base.outFlow[k];
        }
      }
      out.outStart[g + 1] = static_cast<int>(out.outTarget.size());
      for (int k = out.outStart[g]; k < out.outStart[g + 1]; ++k)
        place[out.outTarget[k]] = -1;
    }
  }

  // Each group's teleport layers with their summed flow and weight, in the order
  // these first appear.
  void gatherLayers(const ColumnarLevel& base, const Groups& groups, int numLayers, ColumnarLevel& out)
  {
    const int K = groups.size();
    out.layerStart.clear();
    out.layerId.clear();
    out.layerTeleFlow.clear();
    out.layerTeleWeight.clear();
    if (base.layerStart.empty())
      return;
    std::vector<int> slot(numLayers, -1);
    out.layerStart.assign(K + 1, 0);
    out.layerId.reserve(base.layerId.size());
    out.layerTeleFlow.reserve(base.layerId.size());
    out.layerTeleWeight.reserve(base.layerId.size());
    for (int g = 0; g < K; ++g) {
      const int first = static_cast<int>(out.layerId.size());
      for (int m = groups.start[g]; m < groups.start[g + 1]; ++m) {
        const int i = groups.units[m];
        for (int k = base.layerStart[i]; k < base.layerStart[i + 1]; ++k) {
          const int l = base.layerId[k];
          if (slot[l] < 0) {
            slot[l] = static_cast<int>(out.layerId.size());
            out.layerId.push_back(l);
            out.layerTeleFlow.push_back(0.0);
            out.layerTeleWeight.push_back(0.0);
          }
          out.layerTeleFlow[slot[l]] += base.layerTeleFlow[k];
          out.layerTeleWeight[slot[l]] += base.layerTeleWeight[k];
        }
      }
      out.layerStart[g + 1] = static_cast<int>(out.layerId.size());
      for (int k = first; k < out.layerStart[g + 1]; ++k)
        slot[out.layerId[k]] = -1;
    }
  }
} // namespace

ColumnarBoundaryFlow ColumnarBoundaryFlow::forLeaves(const Level& leaf, bool undirected, bool recordedTeleport)
{
  ColumnarBoundaryFlow flow;
  flow.setUndirected(undirected);
  flow.setRecordedTeleport(recordedTeleport);
  double totalTeleFlow = 0.0;
  for (double tf : leaf.teleFlow)
    totalTeleFlow += tf;
  flow.setTotalTeleFlow(totalTeleFlow);
  if (!leaf.layerStart.empty()) {
    flow.m_kind = TeleportKind::layered;
    int numLayers = 0;
    for (int l : leaf.layerId)
      numLayers = std::max(numLayers, l + 1);
    flow.m_layerTeleFlow.assign(numLayers, 0.0);
    flow.m_layerTeleWeight.assign(numLayers, 0.0);
    for (std::size_t k = 0; k < leaf.layerId.size(); ++k) {
      flow.m_layerTeleFlow[leaf.layerId[k]] += leaf.layerTeleFlow[k];
      flow.m_layerTeleWeight[leaf.layerId[k]] += leaf.layerTeleWeight[k];
    }
  }
  return flow;
}

void ColumnarBoundaryFlow::TeleportSums::reset(const ColumnarBoundaryFlow& flow, const Level& units)
{
  m_kind = flow.teleportKind();
  if (m_kind == TeleportKind::global && units.teleFlow.empty())
    m_kind = TeleportKind::none;
  if (m_kind == TeleportKind::layered && units.layerStart.empty())
    m_kind = TeleportKind::none;
  if (m_kind == TeleportKind::global) {
    m_flow = units.teleFlow;
    m_weight = units.teleWeight;
    return;
  }
  m_cells.clear();
  if (m_kind != TeleportKind::layered)
    return;
  m_numLayers = flow.numLayers();
  m_dense = static_cast<long long>(units.n) * m_numLayers <= kDenseLayerCells;
  if (m_dense) {
    m_flow.assign(static_cast<std::size_t>(units.n) * m_numLayers, 0.0);
    m_weight.assign(static_cast<std::size_t>(units.n) * m_numLayers, 0.0);
  } else {
    m_flow.clear();
    m_weight.clear();
    m_cells.reserve(units.layerId.size());
  }
  for (int u = 0; u < units.n; ++u)
    for (int k = units.layerStart[u]; k < units.layerStart[u + 1]; ++k)
      add(u, units.layerId[k], units.layerTeleFlow[k], units.layerTeleWeight[k]);
}

double ColumnarBoundaryFlow::TeleportSums::betweenModules(int a, int b) const
{
  if (m_kind == TeleportKind::global)
    return m_flow[a] * m_weight[b] + m_flow[b] * m_weight[a];
  if (m_kind != TeleportKind::layered)
    return 0.0;
  double sum = 0.0;
  for (int l = 0; l < m_numLayers; ++l) {
    const Cell ca = cell(a, l), cb = cell(b, l);
    sum += ca.t * cb.w + cb.t * ca.w;
  }
  return sum;
}

void ColumnarBoundaryFlow::TeleportSums::merge(int a, int b)
{
  if (m_kind == TeleportKind::global) {
    m_flow[b] += m_flow[a];
    m_weight[b] += m_weight[a];
    m_flow[a] = 0.0;
    m_weight[a] = 0.0;
    return;
  }
  if (m_kind != TeleportKind::layered)
    return;
  for (int l = 0; l < m_numLayers; ++l) {
    const Cell ca = cell(a, l);
    if (ca.t == 0.0 && ca.w == 0.0)
      continue;
    add(b, l, ca.t, ca.w);
    add(a, l, -ca.t, -ca.w);
  }
}

void ColumnarBoundaryFlow::aggregateLinksAndLayers(const Level& base, const std::vector<int>& assign, int K, Level& out) const
{
  const Groups groups(assign, base.n, K);
  gatherLinks(base, assign, groups, out);
  out.fillIncomingLinks();
  gatherLayers(base, groups, numLayers(), out);
}

ColumnarBoundaryFlow::Level ColumnarBoundaryFlow::aggregate(const Level& base, const std::vector<int>& assign, int K) const
{
  Level out;
  out.n = K;
  out.flow.assign(K, 0.0);
  out.enter.assign(K, 0.0);
  out.exit.assign(K, 0.0);
  out.teleFlow.assign(K, 0.0);
  out.teleWeight.assign(K, 0.0);
  const bool haveTele = !base.teleFlow.empty();
  for (int i = 0; i < base.n; ++i) {
    out.flow[assign[i]] += base.flow[i];
    if (haveTele) {
      out.teleFlow[assign[i]] += base.teleFlow[i];
      out.teleWeight[assign[i]] += base.teleWeight[i];
    }
  }

  aggregateLinksAndLayers(base, assign, K, out);
  // Enter/exit rates: the flow of the links that cross the boundary.
  for (int g = 0; g < K; ++g) {
    out.exit[g] = std::accumulate(out.outFlow.begin() + out.outStart[g], out.outFlow.begin() + out.outStart[g + 1], 0.0);
    out.enter[g] = std::accumulate(out.inFlow.begin() + out.inStart[g], out.inFlow.begin() + out.inStart[g + 1], 0.0);
    if (m_undirected)
      out.exit[g] = out.enter[g] = (out.exit[g] + out.enter[g]) / 2.0;
  }

  // Total rates: add each group's teleport enter/exit from its aggregated sums.
  if (m_kind == TeleportKind::global && haveTele) {
    for (int g = 0; g < K; ++g) {
      out.enter[g] += moduleTeleEnter(out.teleFlow[g], out.teleWeight[g]);
      out.exit[g] += moduleTeleExit(out.teleFlow[g], out.teleWeight[g]);
    }
  }
  if (m_kind == TeleportKind::layered && !out.layerStart.empty()) {
    for (int g = 0; g < K; ++g) {
      for (int k = out.layerStart[g]; k < out.layerStart[g + 1]; ++k) {
        out.enter[g] += layerTeleEnter(out.layerId[k], out.layerTeleFlow[k], out.layerTeleWeight[k]);
        out.exit[g] += layerTeleExit(out.layerId[k], out.layerTeleFlow[k], out.layerTeleWeight[k]);
      }
    }
  }
  return out;
}

ColumnarBoundaryFlow::Level ColumnarBoundaryFlow::slice(const Level& base, const std::vector<int>& units, std::vector<int>& loc, bool indexRateAsFlow) const
{
  const int nP = static_cast<int>(units.size());
  for (int j = 0; j < nP; ++j)
    loc[units[j]] = j;

  Level sub;
  sub.n = nP;
  sub.flow.resize(nP);
  sub.enter.resize(nP);
  sub.exit.resize(nP);
  sub.teleFlow.resize(nP);
  sub.teleWeight.resize(nP);
  sub.outStart.assign(nP + 1, 0);
  for (int j = 0; j < nP; ++j) {
    const int g = units[j];
    sub.flow[j] = indexRateAsFlow ? base.enter[g] : base.flow[g];
    sub.enter[j] = base.enter[g];
    sub.exit[j] = base.exit[g];
    sub.teleFlow[j] = base.teleFlow.empty() ? 0.0 : base.teleFlow[g];
    sub.teleWeight[j] = base.teleWeight.empty() ? 0.0 : base.teleWeight[g];
    for (int k = base.outStart[g]; k < base.outStart[g + 1]; ++k) {
      const int lt = loc[base.outTarget[k]];
      if (lt != -1) {
        sub.outTarget.push_back(lt);
        sub.outFlow.push_back(base.outFlow[k]);
      }
    }
    sub.outStart[j + 1] = static_cast<int>(sub.outTarget.size());
  }
  sub.fillIncomingLinks();

  if (!base.layerStart.empty()) {
    sub.layerStart.assign(nP + 1, 0);
    for (int j = 0; j < nP; ++j) {
      const int g = units[j];
      for (int k = base.layerStart[g]; k < base.layerStart[g + 1]; ++k) {
        sub.layerId.push_back(base.layerId[k]);
        sub.layerTeleFlow.push_back(base.layerTeleFlow[k]);
        sub.layerTeleWeight.push_back(base.layerTeleWeight[k]);
      }
      sub.layerStart[j + 1] = static_cast<int>(sub.layerId.size());
    }
  }

  for (int j = 0; j < nP; ++j)
    loc[units[j]] = -1; // reset scratch
  return sub;
}

} // namespace infomap
