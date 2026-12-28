/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COLUMNARIDS_H_
#define COLUMNARIDS_H_

#include "IdVector.h"

#include <algorithm>
#include <cstddef>
#include <numeric>

namespace infomap {

namespace columnar {

  // values[i] for each i in `indices`
  template <typename T>
  IdVector<T> valuesAt(const IdVector<T>& values, const IdVector<int>& indices)
  {
    IdVector<T> result(indices.size());
    std::transform(indices.begin(), indices.end(), result.begin(), [&](int i) { return values[i]; });
    return result;
  }

  // New ids 0, 1, ... for the ids that are in use, in the order they first appear
  class Renumbering {
  public:
    // Each id is below idLimit
    Renumbering(const IdVector<int>& ids, int idLimit)
        : m_newId(idLimit, -1)
    {
      for (const int id : ids) {
        int& newId = m_newId[id];
        if (newId == -1)
          newId = m_size++;
      }
    }

    int size() const { return m_size; } // the number of ids in use
    int operator[](int id) const { return m_newId[id]; }

    IdVector<int> of(const IdVector<int>& ids) const { return valuesAt(m_newId, ids); }
    // The new id of each leaf, from the id of its unit
    IdVector<int> of(const IdVector<int>& unitIds, const IdVector<int>& leafToUnit) const
    {
      IdVector<int> result(leafToUnit.size());
      std::transform(leafToUnit.begin(), leafToUnit.end(), result.begin(), [&](int unit) { return (*this)[unitIds[unit]]; });
      return result;
    }

  private:
    IdVector<int> m_newId; // -1 for an id that is not in use
    int m_size = 0;
  };

  // The units of each group, in unit order
  class Groups {
  public:
    Groups() = default;
    Groups(const IdVector<int>& groupOfUnit, int numGroups)
        : m_start(numGroups + 1, 0), m_units(groupOfUnit.size())
    {
      for (const int group : groupOfUnit)
        ++m_start[group + 1];
      std::partial_sum(m_start.begin(), m_start.end(), m_start.begin());
      IdVector<int> next(m_start.begin(), m_start.end() - 1);
      int unit = 0;
      for (const int group : groupOfUnit)
        m_units[next[group]++] = unit++;
    }

    int size() const { return static_cast<int>(m_start.size()) - 1; }
    Range<const int*> operator[](int group) const { return rowOf(m_units, m_start, group); }
    int numUnits(int group) const { return m_start[group + 1] - m_start[group]; }

  private:
    IdVector<int> m_start { 0 }; // group g has m_units[m_start[g] .. m_start[g + 1])
    IdVector<int> m_units;
  };

} // namespace columnar

} // namespace infomap

#endif // COLUMNARIDS_H_
