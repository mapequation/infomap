/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MAINMODULES_H_
#define MAINMODULES_H_

#include "PhysicalFlows.h"
#include "../../core/IdVector.h"
#include "../../utils/Range.h"

namespace infomap {

/**
 * The module that has most of the flow of each physical node, and of several the one with the lowest
 * number.
 *
 * Nothing is kept until it is asked for. From then on a move into a module takes a comparison, and
 * one out of the main module makes it unknown until the next time it is asked for.
 */
class MainModules {
public:
  void clear() { m_main.clear(); }

  // Find the main module of a physical node if it is not known
  void update(int physical, int numPhysical, Range<const int*> states, const IdVector<int>& stateModule, const PhysicalFlows& flows);
  // After update(). Returns -1 if no module has flow of the physical node.
  int of(int physical) const { return m_main[physical]; }

  // After a unit has moved, which left module `to` with this much flow of the physical node
  void afterMove(int physical, int from, int to, double flowInTo, const PhysicalFlows& flows);

private:
  IdVector<int> m_main;
};

} // namespace infomap

#endif // MAINMODULES_H_
