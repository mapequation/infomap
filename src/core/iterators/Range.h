/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RANGE_H_
#define RANGE_H_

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

private:
  Iterator m_begin;
  Iterator m_end;
};

} // namespace infomap

#endif // RANGE_H_
