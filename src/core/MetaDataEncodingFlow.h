/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef METADATA_ENCODING_FLOW_H_
#define METADATA_ENCODING_FLOW_H_

#if INFOMAP_FEATURE_METADATA_ENCODING

#include "FlowData.h"

#include <memory>
#include <vector>

namespace infomap {

class StateNetwork;
struct Config;

/**
 * The coded flow of the metadata-dependent encoding of random walks (Bassolas, Holmgren,
 * Marot, Rosvall and Nicosia, Sci. Adv. 8, eabn7558, 2022), in the form the objective reads.
 *
 * A walker restarts at node i at the node's visit rate and steps along the links. Each
 * arrival at a node j other than i is coded with a probability set by the classes of i and
 * j, and a coded step restarts the walker at j. The coded transitions i -> j are the flow
 * that the map equation describes.
 *
 * The flow from a node is kept at three ranges. To single nodes close to it, the neighbours
 * among them, it is kept per node, as a link of its own. Further away it is kept per group
 * of nodes and spread inside the group by visit rate. The groups are nested: the cells (the
 * nodes of one class in one module of the network's own partition) and the classes. A node
 * keeps its flow into every class, into a cell where an even spread of the class's flow
 * would be off by the tolerance, and to the nodes of a cell that in all differ by the
 * tolerance from an even spread of the cell's flow. With a tolerance of zero every flow is
 * kept per node, and the codelength is that of the map equation on the network of all coded
 * transitions.
 *
 * The flow into a group is stored as its difference to the spread of the group above, and
 * the flow on a link as its difference to the spread of the cell, so that the flow from node
 * i to node j is a plain sum of the link from i to j and the groups that hold j:
 *
 *   linkFlow_i(j) + sum over groups g with j in g of flow_i(g) * weight_j(g),   weight_j(g) = visitRate_j / visitRate(g)
 *
 * A link can thus carry negative flow, where a node receives less than its share.
 *
 * This is the form of teleportation to a layer under regularized multilayer flow, with a
 * group in the place of a layer, and it is stored in the same per-layer records.
 */
struct MetaDataEncodingFlow {
  // --- Nodes, by node index of the network ---
  unsigned int numNodes = 0;
  std::vector<unsigned int> nodeClass;
  std::vector<unsigned int> nodeCell;
  std::vector<unsigned int> nodePlainModule; // in the network's own partition, without metadata
  std::vector<double> visitRate;
  // The rate at which steps are coded at the node, and the node's flow in the map equation
  std::vector<double> codedFlow;
  std::vector<double> enterFlow;
  std::vector<double> exitFlow;

  // --- Flow kept per node: rows of out-links, sorted on target. The weight is that of the
  // network's link, and zero where the two nodes are not linked. ---
  std::vector<unsigned int> linkOffsets;
  std::vector<unsigned int> linkTargets;
  std::vector<double> linkWeights;
  std::vector<double> linkFlows;

  // --- Groups: the cells come first, then each coarser level, the classes last ---
  unsigned int numCells = 0;
  unsigned int numClasses = 0;
  std::vector<unsigned int> levelOffsets; // first group of each level, and the number of groups
  std::vector<unsigned int> groupParent; // the group itself at the coarsest level
  std::vector<double> groupVisitRate;
  std::vector<LayerTeleFlowData> groupTotal; // summed over all nodes

  // --- Steps coded later: the groups of each node, sorted on group ---
  std::vector<unsigned int> groupOffsets;
  std::vector<LayerTeleFlowData> groupData;

  // --- How the flows were found ---
  bool exact = true; // the flow into every cell from an exact solve, not only that into every class
  bool direct = false; // and the flow into every node from a direct solve, where that takes less time than sweeps
  unsigned int numSolverIterations = 0; // most iterations of a solve
  unsigned int numSweeps = 0; // most sweeps over the nodes
  double maxRowSumError = 0.0; // largest deviation of a node's coded walkers from all of them

  unsigned int numGroups() const { return static_cast<unsigned int>(groupParent.size()); }
  bool isCell(unsigned int group) const { return group < numCells; }
  bool isCoarsest(unsigned int group) const { return groupParent[group] == group; }

  /**
   * Two-level codelength of a partition, from the flows alone.
   * The search reaches the same value by moving nodes; this is the reference for it.
   */
  double codelength(const std::vector<unsigned int>& modules) const;
};

/**
 * Calculate the coded flow of a network whose flow is calculated.
 *
 * @param network undirected first-order network with a metadata value per node
 * @param plainModules module of each node in a partition of the network without metadata
 * @param config holds the coding probabilities and the tolerance
 */
std::shared_ptr<const MetaDataEncodingFlow> calculateMetaDataEncodingFlow(const StateNetwork& network, const std::vector<unsigned int>& plainModules, const Config& config);

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING

#endif // METADATA_ENCODING_FLOW_H_
