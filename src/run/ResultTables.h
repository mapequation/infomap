/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RESULT_TABLES_H_
#define RESULT_TABLES_H_

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

class StateNetwork;
struct NetworkFlow;
struct PartitionResult;

// What a run ended with, as plain tables for the bindings. The functions need no more than the
// result of the run and the network, so any binding can use them.
//
// `level` is the depth of the modules, where 1 is the top modules and -1 the modules of the
// leaf nodes. With `states`, the nodes of a higher-order network are its state nodes.

struct LinkResult {
  LinkResult() = default;
  LinkResult(unsigned int source, unsigned int target, double weight, double flow)
      : source(source),
        target(target),
        weight(weight),
        flow(flow) {}

  unsigned int source = 0;
  unsigned int target = 0;
  double weight = 0.0;
  double flow = 0.0;
};

// The leaf nodes as one column for each field, so that a binding can hand over a column at a
// time. The paths have different lengths, and are stored after each other.
struct NodeData {
  std::vector<unsigned int> node_id; // Of the physical node
  std::vector<unsigned int> state_id;
  std::vector<unsigned int> module_id; // On the level that was asked for
  std::vector<double> flow;
  std::vector<unsigned int> depth;
  std::vector<unsigned int> layer_id;
  std::vector<unsigned int> child_index;
  std::vector<double> modular_centrality;
  std::vector<unsigned int> path_flat; // The paths after each other
  std::vector<unsigned int> path_len; // The length of the path of each node
};

// fn(name, column) for each column, under the name it has in every binding
template <typename Fn>
void forEachColumn(const NodeData& nodes, Fn&& fn)
{
  fn("node_id", nodes.node_id);
  fn("state_id", nodes.state_id);
  fn("module_id", nodes.module_id);
  fn("flow", nodes.flow);
  fn("depth", nodes.depth);
  fn("layer_id", nodes.layer_id);
  fn("child_index", nodes.child_index);
  fn("modular_centrality", nodes.modular_centrality);
  fn("path_flat", nodes.path_flat);
  fn("path_len", nodes.path_len);
}

// The links as one column for each field, with one value of each link: its weight or its flow
struct LinkColumns {
  std::vector<unsigned int> source;
  std::vector<unsigned int> target;
  std::vector<double> value;
};

template <typename Fn>
void forEachColumn(const LinkColumns& links, Fn&& fn)
{
  fn("source", links.source);
  fn("target", links.target);
  fn("value", links.value);
}

// The numbers of a run, in one piece
struct ResultSummary {
  bool have_memory = false;
  bool directed = false; // As the partition was scored, whatever the flow was calculated from

  double codelength = 0.0;
  double index_codelength = 0.0;
  double module_codelength = 0.0;
  double one_level_codelength = 0.0;
  double relative_codelength_savings = 0.0;
  double entropy_rate = 0.0;
  double meta_codelength = 0.0;
  double meta_entropy = 0.0;
  std::vector<double> codelengths; // Of each trial

  unsigned int num_levels = 0;
  unsigned int num_top_modules = 0;
  unsigned int num_non_trivial_top_modules = 0;
  unsigned int num_leaf_modules = 0;

  unsigned int num_nodes = 0;
  unsigned int num_physical_nodes = 0;
  unsigned int num_links = 0;

  bool flow_converged = true;
  unsigned int flow_iterations = 0;
  double flow_error = 0.0;

  double elapsed_time = 0.0; // In seconds
};

ResultSummary resultSummary(const PartitionResult& result);

// The number of modules of the same flow that would have the entropy that the flow of the
// modules at `level` has. A module of leaf nodes above `level` counts as itself there.
double effectiveNumModules(const PartitionResult& result, int level);

// Each physical node once in each module, on a higher-order network without `states`
NodeData nodeTable(const PartitionResult& result, int level, bool states);

// The module of each node by its id. A physical node can be in several modules, so a
// higher-order network has to be asked for its state nodes.
std::map<unsigned int, unsigned int> modulesByNode(const PartitionResult& result, int level, bool states);

// The modules of each node from the top level down
std::map<unsigned int, std::vector<unsigned int>> multilevelModulesByNode(const PartitionResult& result, bool states);

// The weight of each link
std::map<std::pair<unsigned int, unsigned int>, double> linkValues(const StateNetwork& network);

// The flow of each link
std::map<std::pair<unsigned int, unsigned int>, double> linkFlows(const StateNetwork& network, const NetworkFlow& flow);

// The same as columns, in the same order: by the ids of the source and the target
LinkColumns linkValueColumns(const StateNetwork& network);
LinkColumns linkFlowColumns(const StateNetwork& network, const NetworkFlow& flow);

std::vector<LinkResult> linkTable(const StateNetwork& network, const NetworkFlow& flow);

// The state nodes that have a name of their own. The others go by that of their physical node.
std::map<unsigned int, std::string> stateNodeNames(const StateNetwork& network);

} // namespace infomap

#endif // RESULT_TABLES_H_
