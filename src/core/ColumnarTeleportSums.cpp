/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarTeleportSums.h"

namespace infomap {

namespace {
  constexpr std::int64_t maxTableSize = 1048576; // Cells, with 16 bytes each

  TeleportKind kindOf(const ColumnarBoundaryFlow& flow, const ColumnarLevel& units)
  {
    const TeleportKind kind = flow.teleportKind();
    const bool isMissing = (kind == TeleportKind::global && units.teleFlow.empty())
        || (kind == TeleportKind::layered && units.layerStart.empty());
    return isMissing ? TeleportKind::none : kind;
  }
} // namespace

void TeleportSums::reset(const ColumnarBoundaryFlow& flow, const ColumnarLevel& units)
{
  m_kind = kindOf(flow, units);
  m_sparse.clear();
  if (m_kind == TeleportKind::global) {
    m_flow = units.teleFlow;
    m_weight = units.teleWeight;
  }
  if (m_kind != TeleportKind::layered)
    return;

  m_numLayers = flow.numLayers();
  m_isTable = static_cast<std::int64_t>(units.n) * m_numLayers <= maxTableSize;
  const std::size_t tableSize = m_isTable ? cellOf(units.n, m_numLayers, 0) : 0;
  m_flow.assign(tableSize, 0.0);
  m_weight.assign(tableSize, 0.0);
  if (!m_isTable)
    m_sparse.reserve(units.layerId.size());
  for (int unit = 0; unit < units.n; ++unit)
    for (const auto k : rowPositions(units.layerStart, unit))
      add(unit, units.layerId[k], units.layerTeleFlow[k], units.layerTeleWeight[k]);
}

double TeleportSums::between(const ColumnarLevel& units, int unit, int module) const
{
  switch (m_kind) {
  case TeleportKind::global:
    return betweenAs<TeleportKind::global>(units, unit, module);
  case TeleportKind::layered:
    return betweenAs<TeleportKind::layered>(units, unit, module);
  case TeleportKind::none:
    break;
  }
  return 0.0;
}

double TeleportSums::betweenOwn(const ColumnarLevel& units, int unit, int module) const
{
  switch (m_kind) {
  case TeleportKind::global:
    return betweenOwnAs<TeleportKind::global>(units, unit, module);
  case TeleportKind::layered:
    return betweenOwnAs<TeleportKind::layered>(units, unit, module);
  case TeleportKind::none:
    break;
  }
  return 0.0;
}

void TeleportSums::move(const ColumnarLevel& units, int unit, int from, int to)
{
  if (m_kind == TeleportKind::global)
    moveAs<TeleportKind::global>(units, unit, from, to);
  else if (m_kind == TeleportKind::layered)
    moveAs<TeleportKind::layered>(units, unit, from, to);
}

double TeleportSums::betweenModules(int a, int b) const
{
  if (m_kind == TeleportKind::none)
    return 0.0;
  if (m_kind == TeleportKind::global)
    return m_flow[a] * m_weight[b] + m_flow[b] * m_weight[a];
  double sum = 0.0;
  for (int layer = 0; layer < m_numLayers; ++layer) {
    const Teleportation inA = inLayer(a, layer), inB = inLayer(b, layer);
    sum += inA.flow * inB.weight + inB.flow * inA.weight;
  }
  return sum;
}

void TeleportSums::merge(int from, int into)
{
  if (m_kind == TeleportKind::global) {
    m_flow[into] += m_flow[from];
    m_weight[into] += m_weight[from];
    m_flow[from] = m_weight[from] = 0.0;
  } else if (m_kind == TeleportKind::layered) {
    for (int layer = 0; layer < m_numLayers; ++layer) {
      const Teleportation moved = inLayer(from, layer);
      if (moved.flow == 0.0 && moved.weight == 0.0)
        continue;
      add(into, layer, moved.flow, moved.weight);
      add(from, layer, -moved.flow, -moved.weight);
    }
  }
}

} // namespace infomap
