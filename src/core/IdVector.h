/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef IDVECTOR_H_
#define IDVECTOR_H_

#include "../utils/Range.h"

#include <cstddef>
#include <type_traits>
#include <utility>
#include <vector>

namespace infomap {

// A std::vector with one value for each unit, module or level. Those are numbered with int, where
// -1 is none, and a std::vector is indexed and sized with an unsigned type. The conversion is here
// and not at each use.
template <typename T>
class IdVector : public std::vector<T> {
  using Base = std::vector<T>;

public:
  using typename Base::const_reference;
  using typename Base::reference;
  using typename Base::size_type;

  using Base::Base;
  IdVector() = default;
  explicit IdVector(int size) : Base(static_cast<size_type>(size)) {}
  IdVector(int size, const T& value) : Base(static_cast<size_type>(size), value) {}
  // From a std::vector without a copy. One that copies has to be written out.
  IdVector(Base&& values) noexcept : Base(std::move(values)) {}
  explicit IdVector(const Base& values) : Base(values) {}

  template <typename Id>
  reference operator[](Id id)
  {
    static_assert(std::is_integral<Id>::value, "an id is an integer");
    return Base::operator[](static_cast<size_type>(id));
  }
  template <typename Id>
  const_reference operator[](Id id) const
  {
    static_assert(std::is_integral<Id>::value, "an id is an integer");
    return Base::operator[](static_cast<size_type>(id));
  }

  using Base::assign;
  using Base::reserve;
  using Base::resize;
  void assign(int size, const T& value) { Base::assign(static_cast<size_type>(size), value); }
  void reserve(int size) { Base::reserve(static_cast<size_type>(size)); }
  void resize(int size) { Base::resize(static_cast<size_type>(size)); }
  void resize(int size, const T& value) { Base::resize(static_cast<size_type>(size), value); }
};

template <typename Offset, typename Id>
IndexRange rowPositions(const IdVector<Offset>& offsets, Id row)
{
  return rowPositions(static_cast<const std::vector<Offset>&>(offsets), static_cast<std::size_t>(row));
}

template <typename T, typename Offset, typename Id>
Range<const T*> rowOf(const IdVector<T>& values, const IdVector<Offset>& offsets, Id row)
{
  return rowOf(static_cast<const std::vector<T>&>(values), static_cast<const std::vector<Offset>&>(offsets), static_cast<std::size_t>(row));
}

// Where a table that is stored row by row has a cell, which can be too far in for an int. Row n is
// where a table with n rows ends.
inline std::size_t cellOf(int row, int numColumns, int column)
{
  return static_cast<std::size_t>(row) * static_cast<std::size_t>(numColumns) + static_cast<std::size_t>(column);
}

} // namespace infomap

#endif // IDVECTOR_H_
