/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/
#ifndef SLIM_VECTOR_H_
#define SLIM_VECTOR_H_

#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace infomap {

/**
 * A vector that takes one pointer when it is empty.
 *
 * Its size and capacity sit in front of the elements, where a std::vector keeps
 * three pointers in the object. For a member that most objects leave empty: the nodes of
 * the tree would take up to 2 % more of the memory of a run with a std::vector.
 */
template <typename T>
class SlimVector {
  static_assert(std::is_trivially_copyable<T>::value && std::is_trivially_destructible<T>::value,
                "SlimVector never runs a destructor");
  static_assert(alignof(T) <= alignof(std::max_align_t), "SlimVector allocates with the default alignment");

  struct Header {
    unsigned int size;
    unsigned int capacity;
  };
  // The elements start at the first multiple of their alignment after the header
  static constexpr std::size_t offset = (sizeof(Header) + alignof(T) - 1) / alignof(T) * alignof(T);

  Header* m_block = nullptr;

  T* elements() const noexcept { return reinterpret_cast<T*>(reinterpret_cast<char*>(m_block) + offset); }

  void reallocate(unsigned int capacity)
  {
    auto* block = static_cast<Header*>(::operator new(offset + capacity * sizeof(T)));
    const unsigned int numElements = size();
    new (block) Header { numElements, capacity };
    T* target = reinterpret_cast<T*>(reinterpret_cast<char*>(block) + offset);
    std::uninitialized_copy(begin(), end(), target);
    ::operator delete(m_block);
    m_block = block;
  }

public:
  using value_type = T;
  using size_type = unsigned int;
  using difference_type = std::ptrdiff_t;
  using reference = T&;
  using const_reference = const T&;
  using iterator = T*;
  using const_iterator = const T*;

  SlimVector() = default;
  ~SlimVector() { ::operator delete(m_block); }

  SlimVector(const SlimVector& other)
  {
    if (other.empty())
      return;
    reallocate(other.size());
    std::uninitialized_copy(other.begin(), other.end(), elements());
    m_block->size = other.size();
  }
  SlimVector(SlimVector&& other) noexcept { swap(other); }
  SlimVector& operator=(SlimVector other) noexcept
  {
    swap(other);
    return *this;
  }

  void swap(SlimVector& other) noexcept { std::swap(m_block, other.m_block); }

  unsigned int size() const noexcept { return m_block == nullptr ? 0 : m_block->size; }
  unsigned int capacity() const noexcept { return m_block == nullptr ? 0 : m_block->capacity; }
  bool empty() const noexcept { return size() == 0; }

  iterator begin() noexcept { return m_block == nullptr ? nullptr : elements(); }
  iterator end() noexcept { return begin() + size(); }
  const_iterator begin() const noexcept { return m_block == nullptr ? nullptr : elements(); }
  const_iterator end() const noexcept { return begin() + size(); }

  T& operator[](std::size_t i) noexcept { return elements()[i]; }
  const T& operator[](std::size_t i) const noexcept { return elements()[i]; }

  // Keeps the block, as std::vector does
  void clear() noexcept
  {
    if (m_block != nullptr)
      m_block->size = 0;
  }

  template <typename... Args>
  void emplace_back(Args&&... args)
  {
    // Built first, since an argument can be an element of the block to replace
    const T value(std::forward<Args>(args)...);
    if (size() == capacity()) {
      if (capacity() > std::numeric_limits<unsigned int>::max() / 2)
        throw std::length_error("SlimVector is full");
      reallocate(std::max(1u, 2 * capacity()));
    }
    new (elements() + m_block->size++) T(value);
  }

  void push_back(const T& value) { emplace_back(value); }
};

} // namespace infomap

#endif // SLIM_VECTOR_H_
