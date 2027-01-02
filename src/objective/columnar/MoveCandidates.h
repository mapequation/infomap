/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MOVECANDIDATES_H_
#define MOVECANDIDATES_H_

#include "../../core/IdVector.h"
#include "../../utils/infomath.h"

#include <cstddef>

namespace infomap {

// A module that a unit can move to, with the flow of the links between the two
struct MoveCandidate {
  int module;
  double enter, exit;
};

/**
 * The modules that a unit can move to, each of them once.
 *
 * For each unit: start(), then linked() for each of its links, finishLinked(), and add() for other
 * modules.
 */
class MoveCandidates {
public:
  // Make room for modules with numbers below numModules
  void fit(int numModules)
  {
    if (m_place.size() < static_cast<std::size_t>(numModules))
      m_place.resize(numModules, 0);
  }

  void start(std::size_t numLinks)
  {
    for (const MoveCandidate& candidate : m_list)
      m_place[candidate.module] = 0;
    m_list.clear();
    m_numLinked = 0;
    if (m_linked.size() < numLinks + 1)
      m_linked.resize(numLinks + 1);
  }

  // The candidate for the module at the other end of a link. Whether it is there already is close to
  // random, and a branch on that is slow. So the next free place is always written, but only
  // counted if it is needed.
  INFOMAP_ALWAYS_INLINE MoveCandidate& linked(int module)
  {
    MoveCandidate* const all = m_linked.data();
    int& place = m_place[module];
    all[m_numLinked] = { module, 0.0, 0.0 };
    m_numLinked += place == 0 ? 1 : 0;
    place = place == 0 ? m_numLinked : place;
    return all[place - 1];
  }

  void finishLinked() { m_list.assign(m_linked.begin(), m_linked.begin() + m_numLinked); }

  void add(int module)
  {
    int& place = m_place[module];
    if (place != 0)
      return;
    m_list.push_back({ module, 0.0, 0.0 });
    place = static_cast<int>(m_list.size());
  }

  const IdVector<MoveCandidate>& list() const { return m_list; }
  std::size_t size() const { return m_list.size(); }
  // The position of a module in the list, or -1
  int find(int module) const { return m_place[module] - 1; }

private:
  IdVector<MoveCandidate> m_list;
  IdVector<int> m_place; // For each module the position in the list plus one, or 0
  IdVector<MoveCandidate> m_linked; // Larger than what is in use
  int m_numLinked = 0;
};

} // namespace infomap

#endif // MOVECANDIDATES_H_
