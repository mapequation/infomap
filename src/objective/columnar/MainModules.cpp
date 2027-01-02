/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "MainModules.h"

namespace infomap {

namespace {
  constexpr int none = -1;
  constexpr int unknown = -2;
} // namespace

void MainModules::update(int physical, int numPhysical, Range<const int*> states, const IdVector<int>& stateModule, const PhysicalFlows& flows)
{
  if (m_main.empty())
    m_main.assign(numPhysical, unknown);
  int& main = m_main[physical];
  if (main != unknown)
    return;
  main = none;
  double mainFlow = 0.0;
  for (const int state : states) {
    const int module = stateModule[state];
    const double flow = flows.flow(module, physical);
    if (flow > mainFlow || (flow == mainFlow && flow > 0.0 && module < main)) {
      mainFlow = flow;
      main = module;
    }
  }
}

void MainModules::afterMove(int physical, int from, int to, double flowInTo, const PhysicalFlows& flows)
{
  if (m_main.empty())
    return;
  int& main = m_main[physical];
  if (main == from)
    main = unknown;
  if (main == unknown || main == to || flowInTo <= 0.0)
    return;
  const double mainFlow = main == none ? 0.0 : flows.flow(main, physical);
  if (flowInTo > mainFlow || (flowInTo == mainFlow && to < main))
    main = to;
}

} // namespace infomap
