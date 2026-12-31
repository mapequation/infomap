/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RANGE_H_
#define RANGE_H_

#include <cstddef>
#include <iterator>
#include <vector>
#if __cplusplus >= 202002L
#include <ranges>
#endif

namespace infomap {

// Two iterators as one value, for a range-based for loop or a standard algorithm. It owns nothing.
template <typename Iterator>
class Range {
public:
  using iterator = Iterator;
  using const_iterator = Iterator;

  Range(Iterator begin, Iterator end) : m_begin(begin), m_end(end) {}

  Iterator begin() const { return m_begin; }
  Iterator end() const { return m_end; }
  bool empty() const { return m_begin == m_end; }

private:
  Iterator m_begin;
  Iterator m_end;
};

// An index that steps like an iterator and gives itself, as those of std::views::iota in C++20
class IndexIterator {
public:
  // It gives a value and not a reference, which is an input iterator before C++20
  using iterator_category = std::input_iterator_tag;
  using iterator_concept = std::forward_iterator_tag;
  using value_type = unsigned int;
  using difference_type = std::ptrdiff_t;
  using pointer = void;
  using reference = unsigned int;

  IndexIterator() = default;
  explicit IndexIterator(unsigned int index) : m_index(index) {}

  unsigned int operator*() const { return m_index; }
  IndexIterator& operator++()
  {
    ++m_index;
    return *this;
  }
  IndexIterator operator++(int) { return IndexIterator(m_index++); }

  friend bool operator==(IndexIterator a, IndexIterator b) { return a.m_index == b.m_index; }
  friend bool operator!=(IndexIterator a, IndexIterator b) { return a.m_index != b.m_index; }

private:
  unsigned int m_index = 0;
};

using IndexRange = Range<IndexIterator>;

// In a list of rows one after the other, row i lies from offsets[i] up to offsets[i + 1]. These
// give the positions of a row, for lists that share their offsets, and the values of a row.
template <typename Offset>
IndexRange rowPositions(const std::vector<Offset>& offsets, std::size_t row)
{
  return { IndexIterator(static_cast<unsigned int>(offsets[row])), IndexIterator(static_cast<unsigned int>(offsets[row + 1])) };
}

template <typename T, typename Offset>
Range<const T*> rowOf(const std::vector<T>& values, const std::vector<Offset>& offsets, std::size_t row)
{
  return { values.data() + offsets[row], values.data() + offsets[row + 1] };
}

} // namespace infomap

#if __cplusplus >= 202002L
// Cheap to copy, and its iterators outlive it: std::views and std::ranges take it as it is
template <typename Iterator>
constexpr bool std::ranges::enable_view<infomap::Range<Iterator>> = true;
template <typename Iterator>
constexpr bool std::ranges::enable_borrowed_range<infomap::Range<Iterator>> = true;
#endif

#endif // RANGE_H_
