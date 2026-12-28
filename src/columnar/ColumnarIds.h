/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARIDS_H_
#define COLUMNARIDS_H_

#include "../utils/Range.h"

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <vector>

namespace infomap {

namespace columnar {

  // values[i] for each i in `indices`
  template <typename T>
  std::vector<T> valuesAt(const std::vector<T>& values, const std::vector<int>& indices)
  {
    std::vector<T> result(indices.size());
    std::transform(indices.begin(), indices.end(), result.begin(), [&](int i) { return values[static_cast<std::size_t>(i)]; });
    return result;
  }

  // New ids 0, 1, ... for the ids that are in use, in the order they first appear
  class Renumbering {
  public:
    // Each id is below idLimit
    Renumbering(const std::vector<int>& ids, int idLimit)
        : m_newId(static_cast<std::size_t>(idLimit), -1)
    {
      for (const int id : ids) {
        int& newId = m_newId[static_cast<std::size_t>(id)];
        if (newId == -1)
          newId = m_size++;
      }
    }

    int size() const { return m_size; } // the number of ids in use
    int operator[](int id) const { return m_newId[static_cast<std::size_t>(id)]; }

    std::vector<int> of(const std::vector<int>& ids) const { return valuesAt(m_newId, ids); }
    // The new id of each leaf, from the id of its unit
    std::vector<int> of(const std::vector<int>& unitIds, const std::vector<int>& leafToUnit) const
    {
      std::vector<int> result(leafToUnit.size());
      std::transform(leafToUnit.begin(), leafToUnit.end(), result.begin(), [&](int unit) { return (*this)[unitIds[static_cast<std::size_t>(unit)]]; });
      return result;
    }

  private:
    std::vector<int> m_newId; // -1 for an id that is not in use
    int m_size = 0;
  };

  // The units of each group, in unit order
  class Groups {
  public:
    Groups() = default;
    Groups(const std::vector<int>& groupOfUnit, int numGroups)
        : m_start(static_cast<std::size_t>(numGroups) + 1, 0), m_units(groupOfUnit.size())
    {
      for (const int group : groupOfUnit)
        ++m_start[static_cast<std::size_t>(group) + 1];
      std::partial_sum(m_start.begin(), m_start.end(), m_start.begin());
      std::vector<int> next(m_start.begin(), m_start.end() - 1);
      int unit = 0;
      for (const int group : groupOfUnit)
        m_units[static_cast<std::size_t>(next[static_cast<std::size_t>(group)]++)] = unit++;
    }

    int size() const { return static_cast<int>(m_start.size()) - 1; }
    Range<const int*> operator[](int group) const { return rowOf(m_units, m_start, static_cast<std::size_t>(group)); }
    int numUnits(int group) const { return m_start[static_cast<std::size_t>(group) + 1] - m_start[static_cast<std::size_t>(group)]; }

  private:
    std::vector<int> m_start { 0 }; // group g has m_units[m_start[g] .. m_start[g + 1])
    std::vector<int> m_units;
  };

} // namespace columnar

} // namespace infomap

#endif // COLUMNARIDS_H_
