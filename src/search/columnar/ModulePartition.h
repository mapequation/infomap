/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MODULEPARTITION_H_
#define MODULEPARTITION_H_

#include "../../core/columnar/ColumnarBoundaryFlow.h"
#include "../../core/columnar/ColumnarLevel.h"
#include "../../core/columnar/ColumnarTeleportSums.h"
#include "../../core/IdVector.h"
#include "../../objective/columnar/ColumnarMapEquation.h"

namespace infomap {

class ColumnarProblem;

/**
 * The units of a level in modules, while a search moves them, with the flow of each module and the
 * codelength of the map equation.
 *
 * There are as many modules as units, so that each unit can have its own, and some are empty. The
 * units are the same in all calls after reset(), and are not kept here.
 */
class ModulePartition {
public:
  // Each unit in a module of its own, with the same number
  void reset(const ColumnarLevel& units, const ColumnarProblem& problem);
  // Each unit in the module that it is given
  void reset(const ColumnarLevel& units, const ColumnarProblem& problem, const IdVector<int>& module);

  int moduleOf(int unit) const { return m_module[unit]; }
  const IdVector<int>& modules() const { return m_module; }
  const IdVector<ModuleFlow>& flows() const { return m_flow; }
  const IndexFlow& index() const { return m_index; }
  int numUnitsIn(int module) const { return m_numUnits[module]; }
  bool hasEmptyModule() const { return !m_emptyModules.empty(); }
  int emptyModule() const { return m_emptyModules.back(); }
  double codelength() const { return m_codelength; }

  // The flow in both directions between a unit and a module, or the other units of its own module,
  // given that of the links
  template <TeleportKind Teleport>
  double flowTo(const ColumnarLevel& units, int unit, int module, double linkFlow) const
  {
    return Teleport == TeleportKind::none ? linkFlow : linkFlow + m_teleport.betweenAs<Teleport>(units, unit, module);
  }
  template <TeleportKind Teleport>
  double flowToOwn(const ColumnarLevel& units, int unit, double linkFlow) const
  {
    return Teleport == TeleportKind::none ? linkFlow : linkFlow + m_teleport.betweenOwnAs<Teleport>(units, unit, m_module[unit]);
  }
  TeleportKind teleportKind() const { return m_teleport.kind(); }

  // A unit that moves to another module, with the two modules and the index as they are afterwards
  struct Move {
    int unit, from, to;
    ModuleFlow fromAfter, toAfter;
    IndexFlow indexAfter;
  };
  // An empty module to move to has to be emptyModule()
  Move moveOf(const ColumnarLevel& units, int unit, int to, double flowToOwn, double flowToNew) const;
  double changeOf(const Move& move) const;
  template <TeleportKind Teleport>
  void apply(const ColumnarLevel& units, const Move& move)
  {
    if (Teleport != TeleportKind::none)
      m_teleport.moveAs<Teleport>(units, move.unit, move.from, move.to);
    applyWithoutTeleport(move);
  }

  // The level above, with the modules that are not empty as units. They are numbered in the order
  // the units have them.
  ColumnarLevel aggregate(const ColumnarLevel& units, const ColumnarProblem& problem) const;

private:
  void place(const ColumnarLevel& units, int unit, int to);
  void applyWithoutTeleport(const Move& move);
  void updateSums(const ColumnarProblem& problem);
  void updateCodelength() { m_codelength = (m_index.enterLogEnter - m_enterLogEnter) + (-m_exitLogExit + m_flowLogFlow - m_leafFlowLogFlow); }

  IdVector<int> m_module; // Of each unit
  IdVector<ModuleFlow> m_flow;
  TeleportSums m_teleport;
  IdVector<int> m_numUnits;
  IdVector<int> m_emptyModules;

  IndexFlow m_index;
  double m_enterLogEnter = 0.0, m_exitLogExit = 0.0, m_flowLogFlow = 0.0; // Sums over the modules
  double m_leafFlowLogFlow = 0.0;
  double m_codelength = 0.0;
};

} // namespace infomap

#endif // MODULEPARTITION_H_
