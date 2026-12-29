/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MODULE_SNAPSHOT_H_
#define MODULE_SNAPSHOT_H_

#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

namespace infomap {

/**
 * The module of each leaf node at one point of the search, to tell later which modules
 * still hold just the same nodes.
 */
class ModuleSnapshot {
public:
  static constexpr unsigned int none() noexcept { return std::numeric_limits<unsigned int>::max(); }

  bool empty() const noexcept { return m_moduleOfLeaf.empty(); }

  void clear() noexcept
  {
    m_moduleOfLeaf.clear();
    m_moduleSize.clear();
  }

  //! Take the module index of each leaf node, all below the number of leaf nodes.
  void store(std::vector<unsigned int> moduleOfLeaf)
  {
    m_moduleOfLeaf = std::move(moduleOfLeaf);
    m_moduleSize.assign(m_moduleOfLeaf.size(), 0);
    for (auto module : m_moduleOfLeaf)
      ++m_moduleSize[module];
  }

  //! For each module index in the given partition of the same leaf nodes, the index of the
  //! stored module with the same nodes, or none. An unused index gets none.
  std::vector<unsigned int> findSameModules(const std::vector<unsigned int>& moduleOfLeaf) const
  {
    const auto numLeafs = moduleOfLeaf.size();
    std::vector<unsigned int> same(numLeafs, none());
    if (numLeafs != m_moduleOfLeaf.size())
      return same;
    std::vector<unsigned int> size(numLeafs, 0);
    for (std::size_t i = 0; i < numLeafs; ++i) {
      const auto module = moduleOfLeaf[i];
      if (size[module]++ == 0)
        same[module] = m_moduleOfLeaf[i];
      else if (same[module] != m_moduleOfLeaf[i])
        same[module] = none();
    }
    for (std::size_t module = 0; module < numLeafs; ++module) {
      if (same[module] != none() && size[module] != m_moduleSize[same[module]])
        same[module] = none();
    }
    return same;
  }

private:
  std::vector<unsigned int> m_moduleOfLeaf;
  std::vector<unsigned int> m_moduleSize;
};

} // namespace infomap

#endif // MODULE_SNAPSHOT_H_
