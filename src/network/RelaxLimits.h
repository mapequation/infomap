/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RELAX_LIMITS_H_
#define RELAX_LIMITS_H_

#include "../config/Config.h"
#include "../utils/Console.h"

#include <algorithm>
#include <limits>
#include <string>

namespace infomap {

// How far from its own layer a state node may relax, in each direction. A negative limit
// means no limit. Layer ids can have gaps, so that is the largest difference between two
// ids and not the number of layers.
class RelaxLimits {
public:
  explicit RelaxLimits(const Config& config)
      : m_symmetric(config.multilayerRelaxLimit),
        m_haveDirected(config.multilayerRelaxLimitDown >= 0 || config.multilayerRelaxLimitUp >= 0),
        m_down(std::min(toLimit(config.multilayerRelaxLimit), toLimit(config.multilayerRelaxLimitDown))),
        m_up(std::min(toLimit(config.multilayerRelaxLimit), toLimit(config.multilayerRelaxLimitUp)))
  {
  }

  bool haveLimit() const { return m_haveDirected || m_symmetric >= 0; }

  // Whether a state node in layer1 may relax to layer2. A layer is always within reach
  // of itself, so the intra-layer links are kept with limit 0.
  bool allow(unsigned int layer1, unsigned int layer2) const
  {
    return layer1 >= layer2 ? layer1 - layer2 <= m_down : layer2 - layer1 <= m_up;
  }

  // The lowest layer within the limits of the given layer in either direction
  unsigned int lowestWithinReach(unsigned int layer) const
  {
    const unsigned int reach = std::max(m_down, m_up);
    return layer > reach ? layer - reach : 0;
  }

  void print() const
  {
    if (m_haveDirected) {
      Console::detail(1, "relax limit up: {}", toString(m_up));
      Console::detail(1, "relax limit down: {}", toString(m_down));
    } else if (m_symmetric >= 0) {
      Console::detail(1, "relax limit: {}", m_symmetric);
    }
  }

private:
  static constexpr unsigned int noLimit() { return std::numeric_limits<unsigned int>::max(); }
  static unsigned int toLimit(int limit) { return limit < 0 ? noLimit() : static_cast<unsigned int>(limit); }
  static std::string toString(unsigned int limit) { return limit == noLimit() ? "no limit" : std::to_string(limit); }

  int m_symmetric;
  bool m_haveDirected;
  unsigned int m_down;
  unsigned int m_up;
};

} // namespace infomap

#endif // RELAX_LIMITS_H_
