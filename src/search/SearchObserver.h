/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SEARCH_OBSERVER_H_
#define SEARCH_OBSERVER_H_

#if INFOMAP_CHECK_INVARIANTS

#include <vector>

namespace infomap {

class InfoNode;
class PartitionTree;

/**
 * Told of every codelength that a search decides by, in builds with INFOMAP_CHECK_INVARIANTS.
 *
 * SearchInvariants.h compares an objective with itself, so it accepts an objective that is wrong in
 * the same way everywhere. An observer can price the same modules without the objective, as the
 * oracle of the tests does (test/cpp/reference/SearchOracle.h).
 *
 * A search runs in many trees: one for the whole network, and one for each search within a module or
 * for modules of modules. The nodes of a tree are told of before anything else about it.
 */
class SearchObserver {
public:
  virtual ~SearchObserver() = default;

  // The leaf nodes of the tree are the nodes of the network, in the order of their ids
  virtual void startedFromNetwork(const PartitionTree& tree) = 0;

  // The leaf nodes of the tree are the children of a node in another tree, in their order.
  // Without onlyLinked all of them are, and with it those that have a link.
  virtual void startedWithin(const PartitionTree& tree, const InfoNode& parent, bool nodesAreModules, bool onlyLinked) = 0;

  // Moving the node from the module it is in to another one changes the codelength by this. The
  // module of each of the nodes that move is its index.
  virtual void pricedMove(const PartitionTree& tree, const std::vector<InfoNode*>& nodes, const InfoNode& node, unsigned int newModule, double deltaCodelength) = 0;

  // The nodes are in new modules, and the objective of the tree has the codelength of them
  virtual void pricedPartition(const PartitionTree& tree, const std::vector<InfoNode*>& nodes) = 0;

  // The tree has this codelength
  virtual void pricedTree(const PartitionTree& tree, double codelength, const char* phase) = 0;

  // The codebook of one node of the tree has this codelength
  virtual void pricedCodebook(const PartitionTree& tree, const InfoNode& module, double codelength, const char* phase) = 0;

  // The one that is told, if any. Set it while no search runs.
  static SearchObserver*& current()
  {
    static SearchObserver* observer = nullptr;
    return observer;
  }

protected:
  SearchObserver() = default;
  SearchObserver(const SearchObserver&) = default;
  SearchObserver& operator=(const SearchObserver&) = default;
};

} // namespace infomap

#endif

#endif // SEARCH_OBSERVER_H_
