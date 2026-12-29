/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "PhysicalFlows.h"
#include "../utils/infomath.h"

#include <algorithm>

namespace infomap {

namespace {
  constexpr double smallestFlow = 1e-16; // What rounding can leave when all flow is gone

  // Exactly zero when the flow is gone, as zero is what the search asks for
  double lessFlow(double flow, double removed) { return flow - removed <= smallestFlow ? 0.0 : flow - removed; }
} // namespace

IdVector<std::size_t> PhysicalFlows::tableStarts(const IdVector<int>& numUnits)
{
  IdVector<std::size_t> starts { 0 };
  starts.reserve(numUnits.size() + 1);
  for (const int n : numUnits) {
    std::size_t size = 2;
    while (size < 2 * static_cast<std::size_t>(n))
      size *= 2;
    starts.push_back(starts.back() + size);
  }
  return starts;
}

void PhysicalFlows::reset(int numModules, const IdVector<std::size_t>& tableStart, bool allowArray)
{
  m_numPhysical = static_cast<int>(tableStart.size()) - 1;
  m_tableStart = tableStart;
  m_isArray = allowArray && static_cast<double>(numModules) * static_cast<double>(m_numPhysical) <= maxArraySize;
  if (m_isArray)
    m_array.assign(cellOf(numModules, m_numPhysical, 0), 0.0);
  else
    m_entries.assign(tableStart.back(), Entry { -1, 0, 0.0 });
}

double& PhysicalFlows::addUnit(int module, int physical)
{
  if (m_isArray)
    return m_array[cellOf(module, m_numPhysical, physical)];
  const Table table = tableOf(physical);
  Entry& entry = m_entries[table.first + find(table, module)];
  entry.module = module;
  ++entry.numUnits;
  return entry.flow;
}

void PhysicalFlows::removeUnit(int module, int physical, double flow)
{
  if (m_isArray) {
    double& inModule = m_array[cellOf(module, m_numPhysical, physical)];
    inModule = lessFlow(inModule, flow);
    return;
  }
  const Table table = tableOf(physical);
  const std::size_t place = find(table, module);
  Entry& entry = m_entries[table.first + place];
  if (entry.module < 0)
    return;
  entry.flow = lessFlow(entry.flow, flow);
  if (--entry.numUnits <= 0)
    erase(table, place);
}

void PhysicalFlows::merge(int from, int into, int physical, double flow)
{
  if (m_isArray) {
    m_array[cellOf(into, m_numPhysical, physical)] += flow;
    m_array[cellOf(from, m_numPhysical, physical)] = 0.0;
    return;
  }
  const Table table = tableOf(physical);
  const std::size_t place = find(table, from);
  const Entry old = m_entries[table.first + place];
  if (old.module >= 0)
    erase(table, place);
  Entry& entry = m_entries[table.first + find(table, into)];
  entry.module = into;
  entry.flow += flow;
  entry.numUnits += old.numUnits;
}

void PhysicalFlows::prefetch(int physical) const
{
  if (m_isArray)
    return;
  constexpr std::size_t cacheLine = 64, maxEntries = 32;
  const std::size_t first = m_tableStart[physical];
  const std::size_t last = std::min(m_tableStart[physical + 1], first + maxEntries);
  for (std::size_t i = first; i < last; i += cacheLine / sizeof(Entry))
    INFOMAP_PREFETCH(&m_entries[i]);
}

std::size_t PhysicalFlows::find(const Table& table, int module) const
{
  std::size_t place = table.home(module);
  while (m_entries[table.first + place].module != module && m_entries[table.first + place].module >= 0)
    place = table.next(place);
  return place;
}

// The entries after the one that is removed move back, so that a search from their home still
// finds them before it comes to a free entry
void PhysicalFlows::erase(const Table& table, std::size_t place)
{
  Entry* const entries = m_entries.data() + table.first;
  std::size_t hole = place;
  for (std::size_t i = table.next(hole); entries[i].module >= 0; i = table.next(i)) {
    const std::size_t home = table.home(entries[i].module);
    // In a circle, whether the home lies after the hole and up to the entry
    const bool isAfterHole = hole <= i ? (home > hole && home <= i) : (home > hole || home <= i);
    if (isAfterHole)
      continue;
    entries[hole] = entries[i];
    hole = i;
  }
  entries[hole] = { -1, 0, 0.0 };
}

} // namespace infomap
