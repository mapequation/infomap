/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef VECTOR_MAP_H_
#define VECTOR_MAP_H_

#include <vector>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace infomap {

// The values added for some of the indices 0..capacity-1, in the order they were added, which
// startRound() forgets without going through them
template <typename T>
class VectorMap {
  static_assert(std::is_trivially_destructible<T>::value, "VectorMap never runs a destructor");

public:
  VectorMap(unsigned int capacity = 0)
      : m_capacity(capacity),
        m_values(static_cast<T*>(::operator new(capacity * sizeof(T)))),
        m_redirect(capacity, 0),
        m_maxOffset(std::numeric_limits<unsigned int>::max() - 1 - capacity) {}

  VectorMap(VectorMap&&) = default;
  VectorMap& operator=(VectorMap&&) = default;

  void startRound()
  {
    if (m_size > 0) {
      m_offset += m_size;
      m_size = 0;
    }
    if (m_offset > m_maxOffset) {
      m_redirect.assign(m_capacity, 0);
      m_offset = 1;
    }
  }

  void add(unsigned int index, const T& value)
  {
    if (isSet(index)) {
      m_values[m_redirect[index] - m_offset] += value;
    } else {
      m_redirect[index] = m_offset + m_size;
      // m_values has room for capacity values: callers hold references into it
      // across add() calls, so it must never reallocate within a round.
      ::new (static_cast<void*>(m_values.get() + m_size)) T(value);
      ++m_size;
    }
  }

  bool isSet(unsigned int index) const
  {
    return m_redirect[index] >= m_offset;
  }

  unsigned int size() const
  {
    return m_size;
  }

  unsigned int capacity() const
  {
    return m_capacity;
  }

  T& operator[](unsigned int index)
  {
    return m_values[m_redirect[index] - m_offset];
  }

  // The values in the order they were added. add() of an index that is set ends no iterator.
  T* values() { return m_values.get(); }
  T* begin() { return values(); }
  T* end() { return values() + m_size; }

private:
  struct Free {
    void operator()(T* values) const { ::operator delete(values); }
  };

  unsigned int m_capacity = 0;
  // Not initialised, so that the memory a sweep never reaches is never taken: a node has
  // few neighbouring modules, however many there are in all. A std::vector writes to all of it.
  std::unique_ptr<T[], Free> m_values;
  std::vector<unsigned int> m_redirect;
  unsigned int m_maxOffset = std::numeric_limits<unsigned int>::max() - 1;
  unsigned int m_offset = 1;
  unsigned int m_size = 0;
};

} // namespace infomap

#endif // VECTOR_MAP_H_
