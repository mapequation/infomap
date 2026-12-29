/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PHYSICALFLOWS_H_
#define PHYSICALFLOWS_H_

#include "../core/IdVector.h"

#include <cstddef>
#include <cstdint>

namespace infomap {

/**
 * The flow of each physical node in each module, while a search moves units between modules. The
 * units are state nodes or groups of them.
 *
 * It is an array with a value for every module and physical node if that is small enough. Otherwise
 * each physical node has a hash table of the modules that hold it. A visit of a state node asks for
 * one physical node in many modules, so what it reads lies together.
 */
class PhysicalFlows {
public:
  // The largest number of modules times physical nodes for the array, which is then 64 MB
  static constexpr double maxArraySize = 8e6;

  struct Entry {
    int module; // -1 if the entry is free
    int numUnits; // Units in the module that hold the physical node
    double flow;
  };

  // The first entry of the table of each physical node, given how many units hold each of them. A
  // module has an entry as long as it has such a unit, so a table of twice that size is never full.
  static IdVector<std::size_t> tableStarts(const IdVector<int>& numUnits);

  // Start with no flow. The array can be ruled out, as only the tables give entriesOf().
  void reset(int numModules, const IdVector<std::size_t>& tableStart, bool allowArray);

  double flow(int module, int physical) const
  {
    if (m_isArray)
      return m_array[cellOf(module, m_numPhysical, physical)];
    const Table table = tableOf(physical);
    for (std::size_t i = table.home(module);; i = table.next(i)) {
      if (m_entries[table.first + i].module == module)
        return m_entries[table.first + i].flow;
      if (m_entries[table.first + i].module < 0)
        return 0.0;
    }
  }

  // One more unit of the module holds the physical node. Returns the flow, which the caller adds to.
  double& addUnit(int module, int physical);
  // One unit less, with this much flow
  void removeUnit(int module, int physical, double flow);
  // Give all units and the flow of one module to another
  void merge(int from, int into, int physical, double flow);

  // The table of a physical node, with its free entries
  Range<const Entry*> entriesOf(int physical) const { return rowOf(m_entries, m_tableStart, physical); }
  std::size_t tableSize(int physical) const { return m_tableStart[physical + 1] - m_tableStart[physical]; }

  void prefetch(int physical) const;

private:
  struct Table {
    std::size_t first; // In the list of entries
    std::size_t mask; // The size less one, as that is a power of two

    // The place where the search for a module starts. The multiplier spreads the numbers (Fibonacci
    // hashing), and the high half of the product is the most mixed.
    std::size_t home(int module) const
    {
      const std::uint64_t product = static_cast<std::uint64_t>(static_cast<std::uint32_t>(module)) * 0x9E3779B97F4A7C15ULL;
      return static_cast<std::size_t>(product >> 32U) & mask;
    }
    std::size_t next(std::size_t place) const { return (place + 1) & mask; }
  };

  Table tableOf(int physical) const { return { m_tableStart[physical], tableSize(physical) - 1 }; }
  // The place of a module in the table, or the free one where it would be
  std::size_t find(const Table& table, int module) const;
  void erase(const Table& table, std::size_t place);

  int m_numPhysical = 0;
  bool m_isArray = false;
  IdVector<double> m_array;
  IdVector<Entry> m_entries;
  IdVector<std::size_t> m_tableStart;
};

} // namespace infomap

#endif // PHYSICALFLOWS_H_
