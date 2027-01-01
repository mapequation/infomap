/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef VECTOR_MAP_H_
#define VECTOR_MAP_H_

#include <algorithm>
#include <limits>
#include <vector>

namespace infomap {

// The values added for some of the indices 0..capacity-1, in the order they were added, which
// startRound() forgets without going through them
template <typename T>
class VectorMap {
public:
  explicit VectorMap(unsigned int capacity = 0)
      : m_redirect(capacity, 0),
        m_maxOffset(std::numeric_limits<unsigned int>::max() - 1 - capacity)
  {
    // Room for all values from the start: callers hold references to them across add() calls.
    // Only the memory that is written to is taken, and a node has few neighbouring modules.
    m_values.reserve(capacity);
  }

  void startRound()
  {
    m_offset += size();
    m_values.clear();
    if (m_offset > m_maxOffset) {
      std::fill(m_redirect.begin(), m_redirect.end(), 0);
      m_offset = 1;
    }
  }

  void add(unsigned int index, const T& value)
  {
    if (isSet(index)) {
      (*this)[index] += value;
    } else {
      m_redirect[index] = m_offset + size();
      m_values.push_back(value);
    }
  }

  bool isSet(unsigned int index) const { return m_redirect[index] >= m_offset; }

  unsigned int size() const { return static_cast<unsigned int>(m_values.size()); }

  unsigned int capacity() const { return static_cast<unsigned int>(m_redirect.size()); }

  T& operator[](unsigned int index) { return m_values[m_redirect[index] - m_offset]; }

  // The values in the order they were added. add() of an index that is set ends no iterator.
  T* values() { return m_values.data(); }
  T* begin() { return values(); }
  T* end() { return values() + size(); }

private:
  std::vector<T> m_values;
  std::vector<unsigned int> m_redirect; // The place in m_values of each index, from m_offset on
  unsigned int m_maxOffset;
  unsigned int m_offset = 1;
};

} // namespace infomap

#endif // VECTOR_MAP_H_
