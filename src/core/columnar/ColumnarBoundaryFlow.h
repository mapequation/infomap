/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARBOUNDARYFLOW_H_
#define COLUMNARBOUNDARYFLOW_H_

#include "ColumnarLevel.h"
#include "../IdVector.h"

#include <cstdint>

namespace infomap {

// Which teleportation the boundary rates have: none; that of a walker who can land on any node; or
// that of a walker who lands within the layer it is in, as with regularized multilayer flow, or
// within the groups of its node, as with that of a memory network.
enum class TeleportKind : std::uint8_t { none,
                                         global,
                                         layered };

/**
 * How flow crosses the boundary of a unit: whether links are undirected, and which teleportation is
 * recorded. It makes the levels of the columnar search from each other with the rates that follow.
 *
 * The totals of teleportation are those of the whole network. A search in a part of the network is
 * given this object as it is, and so has the same flow model.
 */
class ColumnarBoundaryFlow {
public:
  ColumnarBoundaryFlow() = default;

  // The flow model of a network with these leaf nodes. If the leaf nodes have layers the walker
  // teleports within them, whether or not recording is asked for.
  static ColumnarBoundaryFlow forLeaves(const ColumnarLevel& leaves, bool undirected, bool recordsTeleportation);

  TeleportKind teleportKind() const { return m_kind; }
  int numLayers() const { return static_cast<int>(m_layerTeleFlow.size()); }

  // How often the codeword of a unit is used: in a module codebook each time the walker visits it,
  // and in an index codebook each time the walker enters it
  enum class UnitFlow : std::uint8_t { visits,
                                       enters };

  /**
   * The level above `base`, where the units with the same number in `group` are one unit.
   * @param group is below numGroups, for each unit of `base`
   * @param unitFlow the flow of `base` that is added up
   */
  ColumnarLevel aggregate(const ColumnarLevel& base, const IdVector<int>& group, int numGroups, UnitFlow unitFlow = UnitFlow::visits) const;

  // The part of aggregate() that sets the links and layers of `groups`. For a search in a part of
  // the network, which knows the rates of its modules: they have flow to nodes outside that part,
  // and `base` has no links there.
  void aggregateLinksAndLayers(const ColumnarLevel& base, const IdVector<int>& group, int numGroups, ColumnarLevel& groups) const;

  /**
   * The part of a level that has the given units and the links between them. The units are numbered
   * by their place in `units`, and have the rates they have in `base`.
   * @param unitFlow the flow the units get: for a search of modules of nodes that of `base`, and
   * for a search of modules of modules their enter flow.
   * @param localId work memory with -1 for each unit of `base`, which it has again afterwards
   */
  static ColumnarLevel slice(const ColumnarLevel& base, const IdVector<int>& units, UnitFlow unitFlow, IdVector<int>& localId);

  // Give the units of a level the flow that a search of modules of them needs
  static void useEnterFlow(ColumnarLevel& level) { level.flow = level.enter; }

private:
  void setLinkRates(ColumnarLevel& groups) const;
  void addTeleportRates(ColumnarLevel& groups) const;

  bool m_undirected = false;
  TeleportKind m_kind = TeleportKind::none;
  double m_totalTeleFlow = 0.0;
  IdVector<double> m_layerTeleFlow, m_layerTeleWeight; // The totals of each layer
};

} // namespace infomap

#endif // COLUMNARBOUNDARYFLOW_H_
