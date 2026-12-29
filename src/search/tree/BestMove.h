/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef BEST_MOVE_H_
#define BEST_MOVE_H_

#include "../../utils/infomath.h"

namespace infomap {

/**
 * The best of the moves that a node can make, as they are weighed one by one.
 *
 * Among moves that are about equally good it is the one to the module that the node has the most
 * flow to, and otherwise the one weighed first.
 */
template <typename Delta>
class BestMove {
public:
  // Not to move is the first alternative, and changes nothing
  BestMove(const Delta& stay, double minImprovement) : m_best(stay), m_strongest(stay), m_minImprovement(minImprovement) {}

  INFOMAP_ALWAYS_INLINE void weigh(const Delta& move, double deltaCodelength)
  {
    if (deltaCodelength < m_deltaCodelength - m_minImprovement) {
      m_best = move;
      m_deltaCodelength = deltaCodelength;
    }
    if (move.deltaExit > m_strongest.deltaExit) {
      m_strongest = move;
      m_deltaCodelengthOfStrongest = deltaCodelength;
    }
  }

  // When all moves are weighed
  INFOMAP_ALWAYS_INLINE void preferStrongestConnection()
  {
    if (m_strongest.module != m_best.module && m_deltaCodelengthOfStrongest <= m_deltaCodelength + m_minImprovement) {
      m_best = m_strongest;
      m_deltaCodelength = m_deltaCodelengthOfStrongest;
    }
  }

  // The flow between the node and the module to move to
  Delta& delta() noexcept { return m_best; }
  unsigned int module() const noexcept { return m_best.module; }
  double deltaCodelength() const noexcept { return m_deltaCodelength; }

private:
  Delta m_best;
  double m_deltaCodelength = 0.0;
  Delta m_strongest;
  double m_deltaCodelengthOfStrongest = 0.0;
  double m_minImprovement;
};

} // namespace infomap

#endif // BEST_MOVE_H_
