/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SUB_MODULES_H_
#define SUB_MODULES_H_

#include "../core/InfoNode.h"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace infomap {

/**
 * The part of its module that the last coarse-tuning found each leaf node in, numbered over all
 * modules.
 *
 * The two-level search leaves it to the recursive search, which does not search a module again that
 * coarse-tuning kept whole.
 */
class SubModules {
public:
  SubModules() = default;
  // One for each leaf node, by its number, or empty if there was no coarse-tuning
  explicit SubModules(std::vector<unsigned int> ofLeaf) noexcept : m_ofLeaf(std::move(ofLeaf)) {}

  // Whether coarse-tuning kept the nodes of a module together
  bool keptWhole(const InfoNode& leafModule) const
  {
    const unsigned int first = of(*leafModule.firstChild());
    return first != none
        && std::all_of(leafModule.begin(), leafModule.end(), [&](const InfoNode& leaf) { return of(leaf) == first; });
  }

  // Before copy(), which threads can then call for a leaf node each
  void prepare(std::size_t numLeafNodes)
  {
    if (m_ofLeaf.empty())
      m_ofLeaf.assign(numLeafNodes, unsigned { none });
  }

  // Take that of a leaf node in a search within its module, if it has one there
  void copy(const InfoNode& leaf, const SubModules& other, const InfoNode& otherLeaf) noexcept
  {
    const unsigned int subModule = other.of(otherLeaf);
    if (subModule != none)
      m_ofLeaf[leaf.number] = subModule;
  }

private:
  static constexpr unsigned int none = 0xffffffffu;
  unsigned int of(const InfoNode& leaf) const noexcept { return m_ofLeaf.empty() ? none : m_ofLeaf[leaf.number]; }

  std::vector<unsigned int> m_ofLeaf;
};

} // namespace infomap

#endif // SUB_MODULES_H_
