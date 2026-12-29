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

namespace infomap {

/**
 * One level of the columnar search, with an array for each property of its units. The units are the
 * leaf nodes at the lowest level and modules above it.
 *
 * The links are stored row by row: unit i has the outgoing links outStart[i] up to outStart[i + 1],
 * and the incoming links the same way.
 *
 * enter and exit are the rates that the map equation charges: the flow of the links that cross the
 * boundary of the unit and, if teleportation is recorded, the teleportation that crosses it. The
 * latter does not add up over the units of a module, as some of it stays inside. So what a move or
 * a merge brings inside is taken off, for teleportation (TeleportSums) as for links.
 *
 * Teleportation is described by the flow that teleports from each unit and the share of all
 * teleportation that lands on it, which do add up. Where a walker teleports within its own layer
 * they are kept per layer, row by row in layerId, layerTeleFlow and layerTeleWeight, and teleFlow is
 * zero. The four arrays of the layers are empty otherwise. If teleportation is not recorded, teleFlow
 * and teleWeight are empty or zero.
 *
 * The leaf level is the largest object of a run, with 24 bytes for each link, so it is made once and
 * lent to the searches.
 */
struct ColumnarLevel {
  int n = 0; // The number of units
  IdVector<double> flow, enter, exit;
  IdVector<double> teleFlow, teleWeight;
  IdVector<int> layerStart, layerId;
  IdVector<double> layerTeleFlow, layerTeleWeight;
  IdVector<int> outStart, outTarget;
  IdVector<double> outFlow;
  // Empty if nobody asks for them, see makeColumnarLeafLevel()
  IdVector<int> inStart, inTarget;
  IdVector<double> inFlow;

  // Make the incoming links from the outgoing ones, which are complete. Those of a unit come in the
  // order of the units they come from.
  void fillIncomingLinks();
};

} // namespace infomap

#endif // COLUMNARLEVEL_H_
