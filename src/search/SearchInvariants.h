/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SEARCH_INVARIANTS_H_
#define SEARCH_INVARIANTS_H_

namespace infomap {

class InfoNode;
class PartitionTree;

// Checks in debug, sanitizer and fuzz builds, where INFOMAP_CHECK_INVARIANTS is set. Each throws
// InfomapError naming `phase` on the first violation.
#if INFOMAP_CHECK_INVARIANTS

// The flow of the tree: total flow, no negative flow, enter and exit flow that balance at every
// module, and module flow that equals the sum of its children
void checkInvariants(const PartitionTree& tree, const char* phase);

// The codelength that the search tracked has to be the one that the objective prices the tree to
void checkCodelength(const PartitionTree& tree, double tracked, double priced, const char* phase);

// The same for the two-level partition that the search ended on
void checkPartitionCodelength(const PartitionTree& tree);

// Tell the observer, if there is one (see SearchObserver.h)
void observeStart(const PartitionTree& tree);
void observeStartWithin(const PartitionTree& tree, const InfoNode& parent, bool nodesAreModules, bool onlyLinked);
void observeTree(const PartitionTree& tree, double codelength, const char* phase);
void observeCodebook(const PartitionTree& tree, const InfoNode& module, double codelength, const char* phase);

#else

inline void checkInvariants(const PartitionTree& /*tree*/, const char* /*phase*/) {}
inline void checkCodelength(const PartitionTree& /*tree*/, double /*tracked*/, double /*priced*/, const char* /*phase*/) {}
inline void checkPartitionCodelength(const PartitionTree& /*tree*/) {}
inline void observeStart(const PartitionTree& /*tree*/) {}
inline void observeStartWithin(const PartitionTree& /*tree*/, const InfoNode& /*parent*/, bool /*nodesAreModules*/, bool /*onlyLinked*/) {}
inline void observeTree(const PartitionTree& /*tree*/, double /*codelength*/, const char* /*phase*/) {}
inline void observeCodebook(const PartitionTree& /*tree*/, const InfoNode& /*module*/, double /*codelength*/, const char* /*phase*/) {}

#endif

} // namespace infomap

#endif // SEARCH_INVARIANTS_H_
