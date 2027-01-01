/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef ID_MAP_H_
#define ID_MAP_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace infomap {

/**
 * Entries by unsigned id, iterated in id order: the part of std::map a network needs for
 * its nodes, without an allocation per entry. With std::map, reading a network takes a tenth
 * more memory and 4 to 8 % more instructions.
 *
 * The entries lie in blocks in the order they were added and never move, so a pointer or
 * reference to one stays valid. An iterator does not outlive an insertion. Entries added
 * in id order need nothing more. The first lookup of an id below the largest builds a hash
 * index, and iteration sorts the list of entries if any was added out of order. So the
 * first read after such an insertion must not race with another, unless compact() is
 * called in between.
 */
template <typename Value, typename Id = unsigned int>
class IdMap {
public:
  using value_type = std::pair<const Id, Value>;

private:
  using Entries = std::vector<value_type*>;

  template <typename Entry>
  class Iterator {
  public:
    using iterator_category = std::bidirectional_iterator_tag;
    using value_type = std::remove_const_t<Entry>;
    using difference_type = std::ptrdiff_t;
    using pointer = Entry*;
    using reference = Entry&;

    Iterator() = default;
    explicit Iterator(typename Entries::const_iterator position) : m_position(position) {}
    // From iterator to const_iterator
    template <typename Other, typename = std::enable_if_t<std::is_same<const Other, Entry>::value>>
    Iterator(const Iterator<Other>& other) : m_position(other.m_position)
    {
    }

    reference operator*() const { return **m_position; }
    pointer operator->() const { return *m_position; }

    Iterator& operator++()
    {
      ++m_position;
      return *this;
    }
    Iterator operator++(int) { return Iterator(m_position++); }
    Iterator& operator--()
    {
      --m_position;
      return *this;
    }
    Iterator operator--(int) { return Iterator(m_position--); }

    friend bool operator==(const Iterator& a, const Iterator& b) { return a.m_position == b.m_position; }
    friend bool operator!=(const Iterator& a, const Iterator& b) { return a.m_position != b.m_position; }

  private:
    template <typename>
    friend class Iterator;

    typename Entries::const_iterator m_position;
  };

public:
  using iterator = Iterator<value_type>;
  using const_iterator = Iterator<const value_type>;

  IdMap() = default;
  ~IdMap() = default;
  // The entries point into the blocks
  IdMap(const IdMap&) = delete;
  IdMap& operator=(const IdMap&) = delete;
  IdMap(IdMap&&) = delete;
  IdMap& operator=(IdMap&&) = delete;

  std::size_t size() const noexcept { return m_entries.size(); }
  bool empty() const noexcept { return m_entries.empty(); }
  // The largest id, 0 if empty
  Id maxId() const noexcept { return m_maxId; }

  /**
   * Add an entry unless the id has one.
   * @return the entry of the id, and whether it was added
   */
  template <typename... Args>
  std::pair<iterator, bool> emplace(Id id, Args&&... args)
  {
    const bool isLast = m_entries.empty() || id > m_maxId;
    if (!isLast) {
      const std::size_t position = indexedPosition(id);
      if (position != m_entries.size())
        return { iterator(m_entries.cbegin() + static_cast<std::ptrdiff_t>(position)), false };
      m_ordered = false;
    }
    if (m_blocks.empty() || m_blocks.back().size() == m_blocks.back().capacity()) {
      const std::size_t blockSize = std::min<std::size_t>(std::max<std::size_t>(m_entries.size(), 8), 4096);
      m_blocks.emplace_back();
      m_blocks.back().reserve(blockSize);
    }
    auto& block = m_blocks.back();
    block.emplace_back(std::piecewise_construct, std::forward_as_tuple(id), std::forward_as_tuple(std::forward<Args>(args)...));
    m_entries.push_back(&block.back());
    m_maxId = isLast ? id : m_maxId;
    if (!m_slots.empty()) {
      if (2 * m_entries.size() > m_slots.size())
        buildIndex();
      else
        addToIndex(m_entries.size() - 1);
    }
    return { iterator(m_entries.cend() - 1), true };
  }

  void clear() noexcept
  {
    Entries().swap(m_entries);
    std::vector<unsigned int>().swap(m_slots);
    std::vector<std::vector<value_type>>().swap(m_blocks);
    m_maxId = 0;
    m_ordered = true;
  }

  // When the entries are all there: put them in order, so that threads can read them, and free what
  // only insertions need. That is the slack of the list of entries, and the hash index, which the
  // next insertion of an id below the largest builds again. Ends the iterators, as an insertion does.
  void compact() const
  {
    ordered();
    std::vector<unsigned int>().swap(m_slots);
    m_entries.shrink_to_fit();
  }

  iterator begin() { return iterator(ordered().cbegin()); }
  iterator end() { return iterator(ordered().cend()); }
  const_iterator begin() const { return const_iterator(ordered().cbegin()); }
  const_iterator end() const { return const_iterator(ordered().cend()); }

  const_iterator find(Id id) const
  {
    const auto entry = lower_bound(id);
    return entry != end() && entry->first == id ? entry : end();
  }
  // The value of the id or null, for lookups between insertions: through the hash index, so that
  // the entries are not sorted again for each
  const Value* findIndexed(Id id)
  {
    if (m_entries.empty() || id > m_maxId)
      return nullptr;
    const std::size_t position = indexedPosition(id);
    return position != m_entries.size() ? &m_entries[position]->second : nullptr;
  }
  std::size_t count(Id id) const { return find(id) != end() ? 1 : 0; }
  const Value& at(Id id) const
  {
    const auto entry = find(id);
    if (entry == end())
      throw std::out_of_range("IdMap has no entry of the id");
    return entry->second;
  }

  // The first entry with at least this id
  const_iterator lower_bound(Id id) const
  {
    const auto& entries = ordered();
    return const_iterator(std::lower_bound(entries.cbegin(), entries.cend(), id, [](const value_type* entry, Id bound) { return entry->first < bound; }));
  }

private:
  const Entries& ordered() const
  {
    if (!m_ordered) {
      std::sort(m_entries.begin(), m_entries.end(), [](const value_type* a, const value_type* b) { return a->first < b->first; });
      m_ordered = true;
      // The index holds positions in the list
      std::vector<unsigned int>().swap(m_slots);
    }
    return m_entries;
  }

  // The position of the id in the list of entries, or its size
  std::size_t indexedPosition(Id id)
  {
    if (m_slots.empty())
      buildIndex();
    for (std::size_t slot = firstSlot(id);; slot = (slot + 1) & (m_slots.size() - 1)) {
      if (m_slots[slot] == 0)
        return m_entries.size();
      if (m_entries[m_slots[slot] - 1]->first == id)
        return m_slots[slot] - 1;
    }
  }

  void buildIndex()
  {
    std::size_t capacity = 16;
    m_shift = 60;
    while (capacity < 4 * m_entries.size()) {
      capacity *= 2;
      --m_shift;
    }
    m_slots.assign(capacity, 0);
    for (std::size_t i = 0; i < m_entries.size(); ++i)
      addToIndex(i);
  }

  void addToIndex(std::size_t position)
  {
    std::size_t slot = firstSlot(m_entries[position]->first);
    while (m_slots[slot] != 0)
      slot = (slot + 1) & (m_slots.size() - 1);
    m_slots[slot] = static_cast<unsigned int>(position + 1);
  }

  // The top bits of a multiplicative hash
  std::size_t firstSlot(Id id) const { return static_cast<std::size_t>((id * std::uint64_t { 0x9E3779B97F4A7C15 }) >> m_shift); }

  std::vector<std::vector<value_type>> m_blocks;
  // Mutable is what only says how to find an entry
  mutable Entries m_entries;
  mutable bool m_ordered = true;
  Id m_maxId = 0;
  // Open addressing: one more than a position in m_entries, 0 for a free slot
  mutable std::vector<unsigned int> m_slots;
  unsigned int m_shift = 60;
};

} // namespace infomap

#endif // ID_MAP_H_
