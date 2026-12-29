/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef METADATA_ENCODING_SEARCH_H_
#define METADATA_ENCODING_SEARCH_H_

#if INFOMAP_FEATURE_METADATA_ENCODING

#include <vector>

namespace infomap {

struct Config;
struct MetaDataEncodingFlow;
class Network;
class PartitionSearch;
class PartitionTree;

/**
 * The two-level search under the metadata-dependent encoding.
 *
 * A class can gain from standing in one module where no node, module or pair of modules
 * gains from moving. This search therefore also prices that move, and it can also start
 * from the cells and from the modules of the network without its metadata, where the
 * modules already follow the classes.
 */
class MetaDataEncodingSearch {
public:
  explicit MetaDataEncodingSearch(PartitionSearch& search);

  // The cells and the modules without metadata are the same in every trial of a run, so the
  // starts from them are for one trial to make
  void run(bool alsoFromMetaDataPartitions);

private:
  // The whole two-level search from the partition that the tree has
  void searchTwoLevel();

  // Start from a module for each leaf node, and search on for at most that many tune iterations
  void searchFrom(const std::vector<unsigned int>& modules, unsigned int tuneIterationLimit);

  // Class moves until none gains, each round followed by a two-level search. Returns the
  // number of moves.
  unsigned int searchWithClassMoves();

  // Gather classes one at a time while that shortens the code. Returns the number of moves.
  unsigned int moveClasses();

  // Numbered in the order of the leaf nodes
  std::vector<unsigned int> topModuleOfLeafNodes() const;

  PartitionSearch& m_search;
  PartitionTree& m_tree;
  const MetaDataEncodingFlow& m_flow;
};

// The module of each node in a two-level search of the network by its links alone, with the
// settings of the given search. The cells of the coded flow are the nodes of one class in one
// of these modules.
std::vector<unsigned int> searchModulesWithoutMetaData(const PartitionSearch& search, const Network& network);

// The nodes of one class in a module can gain from leaving it together where no single node
// does, and the sub-modules that coarse-tuning moves follow the links, not the classes. Split
// each sub-module by cell, so that such a part can move as one.
void splitSubModulesByCell(const PartitionTree& tree, std::vector<unsigned int>& subModuleOfEachLeaf);

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING

#endif // METADATA_ENCODING_SEARCH_H_
