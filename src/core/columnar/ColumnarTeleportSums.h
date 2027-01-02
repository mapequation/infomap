/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARTELEPORTSUMS_H_
#define COLUMNARTELEPORTSUMS_H_

#include "ColumnarBoundaryFlow.h"
#include "ColumnarLevel.h"
#include "../IdVector.h"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace infomap {

/**
 * The teleportation of each module while a search moves the units of a level between modules.
 *
 * A move or a merge takes the flow between its parts off their enter and exit flow. This gives the
 * teleportation of that flow, in both directions: between parts a and b it is
 * teleFlow(a) * teleWeight(b) + teleFlow(b) * teleWeight(a), summed over the layers if the walker
 * teleports within them. It is zero if teleportation is not recorded.
 *
 * The functions with the kind as a template argument are for the move loop, which asks for the kind
 * once and then runs code that is made for it.
 */
class TeleportSums {
public:
  // Each unit is in a module of its own, with the same number
  void reset(const ColumnarBoundaryFlow& flow, const ColumnarLevel& units);

  TeleportKind kind() const { return m_kind; }

  // Between a unit and a module that it is not in
  template <TeleportKind Kind>
  double betweenAs(const ColumnarLevel& units, int unit, int module) const
  {
    if (Kind == TeleportKind::global)
      return units.teleFlow[unit] * m_weight[module] + m_flow[module] * units.teleWeight[unit];
    double sum = 0.0;
    for (const auto k : rowPositions(units.layerStart, unit)) {
      const Teleportation other = inLayer(module, units.layerId[k]);
      sum += units.layerTeleFlow[k] * other.weight + other.flow * units.layerTeleWeight[k];
    }
    return sum;
  }

  // Between a unit and the other units of its module
  template <TeleportKind Kind>
  double betweenOwnAs(const ColumnarLevel& units, int unit, int module) const
  {
    if (Kind == TeleportKind::global) {
      const double flow = units.teleFlow[unit], weight = units.teleWeight[unit];
      return flow * (m_weight[module] - weight) + (m_flow[module] - flow) * weight;
    }
    double sum = 0.0;
    for (const auto k : rowPositions(units.layerStart, unit)) {
      const Teleportation all = inLayer(module, units.layerId[k]);
      const double flow = units.layerTeleFlow[k], weight = units.layerTeleWeight[k];
      sum += flow * (all.weight - weight) + (all.flow - flow) * weight;
    }
    return sum;
  }

  template <TeleportKind Kind>
  void moveAs(const ColumnarLevel& units, int unit, int from, int to)
  {
    if (Kind == TeleportKind::global) {
      m_flow[from] -= units.teleFlow[unit];
      m_weight[from] -= units.teleWeight[unit];
      m_flow[to] += units.teleFlow[unit];
      m_weight[to] += units.teleWeight[unit];
      return;
    }
    for (const auto k : rowPositions(units.layerStart, unit)) {
      const int layer = units.layerId[k];
      add(from, layer, -units.layerTeleFlow[k], -units.layerTeleWeight[k]);
      add(to, layer, units.layerTeleFlow[k], units.layerTeleWeight[k]);
    }
  }

  double between(const ColumnarLevel& units, int unit, int module) const;
  double betweenOwn(const ColumnarLevel& units, int unit, int module) const;
  void move(const ColumnarLevel& units, int unit, int from, int to);

  double betweenModules(int a, int b) const;
  // Put all of module `from` in module `into`
  void merge(int from, int into);

  // The teleFlow and teleWeight of a module: zero unless the walker can land on any node
  double flowOf(int module) const { return m_kind == TeleportKind::global ? m_flow[module] : 0.0; }
  double weightOf(int module) const { return m_kind == TeleportKind::global ? m_weight[module] : 0.0; }

private:
  struct Teleportation {
    double flow = 0.0, weight = 0.0;
  };

  Teleportation inLayer(int module, int layer) const
  {
    if (m_isTable)
      return { m_flow[cellOf(module, m_numLayers, layer)], m_weight[cellOf(module, m_numLayers, layer)] };
    const auto& layers = m_layersOf[module];
    const auto it = positionOf(layers, layer);
    if (it == layers.end() || it->layer != layer)
      return {};
    return *it;
  }

  void add(int module, int layer, double flow, double weight)
  {
    if (m_isTable) {
      m_flow[cellOf(module, m_numLayers, layer)] += flow;
      m_weight[cellOf(module, m_numLayers, layer)] += weight;
      return;
    }
    auto& layers = m_layersOf[module];
    const auto position = positionOf(layers, layer);
    if (position != layers.end() && position->layer == layer)
      add(layers[static_cast<std::size_t>(position - layers.begin())], flow, weight);
    else
      layers.insert(position, { { flow, weight }, layer });
  }

  static void add(Teleportation& sum, double flow, double weight)
  {
    sum.flow += flow;
    sum.weight += weight;
  }

  struct InLayer : Teleportation {
    InLayer(const Teleportation& teleportation, int layer) : Teleportation(teleportation), layer(layer) {}
    int layer;
  };
  using Layers = std::vector<InLayer>; // By ascending layer

  static Layers::const_iterator positionOf(const Layers& layers, int layer)
  {
    return std::lower_bound(layers.begin(), layers.end(), layer, [](const InLayer& a, int b) { return a.layer < b; });
  }

  TeleportKind m_kind = TeleportKind::none;
  // One value for each module, or with layers a table with a row for each module. Most modules have
  // few of the layers, so if the table would be large each module has a list of its layers instead.
  IdVector<double> m_flow, m_weight;
  int m_numLayers = 0;
  bool m_isTable = true;
  IdVector<Layers> m_layersOf;
};

} // namespace infomap

#endif // COLUMNARTELEPORTSUMS_H_
