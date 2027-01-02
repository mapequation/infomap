#include "infomap.h"

#include "src/Infomap.h"
#include "src/core/iterators/InfomapIterator.h"
#include "src/network/Network.h"
#include "src/network/NetworkColumns.h"
#include "src/run/ResultTables.h"
#include "src/utils/Features.h"
#include "src/utils/Log.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef INFOMAP_R
#include "src/config/ProgramInterface.h" // CleanExit
#else
// Both are defined in main.cpp
namespace infomap {
int run(const std::string& flags);
extern InterruptCallback g_runInterruptCallback;
} // namespace infomap
#endif

using namespace infomap;

// One of the two is set
struct infomap_handle {
  std::unique_ptr<Network> network;
  std::unique_ptr<Infomap> engine;
};

namespace {

using Ids = std::vector<unsigned int>;
using Numbers = std::vector<double>;
using Names = std::vector<std::string>;

// ===================================================
// Columns out
// ===================================================

class Answer {
public:
  Answer(infomap_emit emit, void* context) : m_emit(emit), m_context(context) { }

  void operator()(const char* name, const Ids& values) const { give(name, 'I', values.data(), values.size()); }
  void operator()(const char* name, const Numbers& values) const { give(name, 'd', values.data(), values.size()); }
  void operator()(const char* name, const std::vector<char>& values) const { give(name, '?', values.data(), values.size()); }
  void operator()(const char* name, unsigned int value) const { give(name, 'I', &value, 1); }
  void operator()(const char* name, double value) const { give(name, 'd', &value, 1); }
  void operator()(const char* name, bool value) const { give(name, '?', &value, 1); }
  void operator()(const char* name, const std::string& value) const { give(name, 's', value.c_str(), value.size() + 1); }
  void operator()(const char* name, const Names& values) const
  {
    std::string text;
    for (const auto& value : values)
      text.append(value.c_str(), value.size() + 1);
    give(name, 's', text.data(), text.size());
  }
  // Would otherwise be taken as true or false
  void operator()(const char* name, const char* value) const { (*this)(name, std::string(value)); }

private:
  void give(const char* name, char type, const void* data, std::size_t size) const
  {
    const infomap_column column { name, type, data, size, 0 };
    if (m_emit != nullptr)
      m_emit(m_context, &column);
  }

  infomap_emit m_emit;
  void* m_context;
};

// ===================================================
// Columns in
// ===================================================

// A cast alone would make another id of one such as 1.5 or -1
template <typename T>
unsigned int toId(T value, const std::string& name)
{
  constexpr auto maxId = std::numeric_limits<unsigned int>::max();
  const auto refuse = [&name](const char* why) { throw std::runtime_error(std::string("The input contains ") + why + " " + name); };
  if (std::is_floating_point<T>::value) {
    const auto number = static_cast<double>(value);
    if (!(number >= 0.0 && number <= static_cast<double>(maxId))) // Also for NaN
      refuse("invalid");
    if (number != std::floor(number))
      refuse("non-integer");
  } else if (value < T(0)) {
    refuse("negative");
  } else if (static_cast<std::uint64_t>(value) > maxId) {
    refuse("out-of-range");
  }
  return static_cast<unsigned int>(value);
}

struct Rows {
  std::size_t first, last;
};

template <typename T, typename Read>
void readAs(const infomap_column& column, Rows rows, Read read)
{
  const auto stride = column.stride != 0 ? column.stride : sizeof(T);
  const auto* data = static_cast<const char*>(column.data) + rows.first * stride;
  for (std::size_t i = rows.first; i < rows.last; ++i, data += stride) {
    T value;
    std::memcpy(&value, data, sizeof(T)); // It may be unaligned
    read(value);
  }
}

template <typename Read>
void forEachNumber(const infomap_column& column, Rows rows, Read read)
{
  switch (column.type) {
  case 'd':
    return readAs<double>(column, rows, read);
  case 'f':
    return readAs<float>(column, rows, read);
  case 'q':
    return readAs<std::int64_t>(column, rows, read);
  case 'i':
    return readAs<std::int32_t>(column, rows, read);
  case 'h':
    return readAs<std::int16_t>(column, rows, read);
  case 'b':
    return readAs<std::int8_t>(column, rows, read);
  case 'Q':
    return readAs<std::uint64_t>(column, rows, read);
  case 'I':
    return readAs<std::uint32_t>(column, rows, read);
  case 'H':
    return readAs<std::uint16_t>(column, rows, read);
  case 'B':
  case '?':
    return readAs<std::uint8_t>(column, rows, read);
  default:
    throw std::runtime_error(std::string("Column \"") + column.name + "\" has no type of numbers");
  }
}

// The columns of a table, each asked for by name. done() refuses those that nobody asked for.
class Table {
public:
  Table(const char* name, const infomap_column* columns, std::size_t size) : m_name(name), m_columns(columns), m_size(size), m_isRead(size) { }

  bool has(const char* name) { return find(name) != nullptr; }

  Ids ids(const char* name)
  {
    Ids ids;
    const auto& column = get(name);
    const auto rows = rowsOf(column);
    ids.reserve(rows.last - rows.first);
    std::string label(name);
    for (auto& c : label)
      c = c == '_' ? ' ' : c;
    forEachNumber(column, rows, [&](auto value) { ids.push_back(toId(value, label)); });
    return ids;
  }

  Numbers numbers(const char* name)
  {
    Numbers numbers;
    const auto& column = get(name);
    const auto rows = rowsOf(column);
    numbers.reserve(rows.last - rows.first);
    forEachNumber(column, rows, [&](auto value) { numbers.push_back(static_cast<double>(value)); });
    return numbers;
  }

  Numbers weights(std::size_t size) { return has("weight") ? numbers("weight") : Numbers(size, 1.0); }

  Names texts(const char* name)
  {
    Names names;
    const auto& column = get(name);
    if (column.type != 's')
      throw std::runtime_error(std::string("Column \"") + name + "\" is not text");
    const auto* text = static_cast<const char*>(column.data);
    for (std::size_t i = 0; i < column.size; i += names.back().size() + 1)
      names.emplace_back(text + i);
    return names;
  }

  // The value of an argument
  double number(const char* name, double otherwise) { return has(name) ? one(numbers(name), name) : otherwise; }
  std::string text(const char* name) { return has(name) ? one(texts(name), name) : std::string(); }

  // Calls add() for some of the rows at a time, which is what ids() and numbers() then give, so that
  // the links of a large network are not held twice
  template <typename Add>
  void inParts(Add add)
  {
    std::size_t numRows = 0;
    for (std::size_t i = 0; i < m_size; ++i)
      numRows = std::max(numRows, m_columns[i].size);
    constexpr std::size_t rowsInPart = 4096;
    for (std::size_t first = 0; first == 0 || first < numRows; first += rowsInPart) {
      m_rows = { first, first + rowsInPart };
      add();
    }
    m_rows = allRows();
  }

  void done() const
  {
    for (std::size_t i = 0; i < m_size; ++i)
      if (!m_isRead[i])
        throw std::runtime_error(std::string("Table \"") + m_name + "\" has no column \"" + m_columns[i].name + "\"");
  }

private:
  static Rows allRows() { return { 0, std::numeric_limits<std::size_t>::max() }; }

  Rows rowsOf(const infomap_column& column) const { return { std::min(m_rows.first, column.size), std::min(m_rows.last, column.size) }; }

  const infomap_column* find(const char* name)
  {
    for (std::size_t i = 0; i < m_size; ++i)
      if (std::strcmp(m_columns[i].name, name) == 0) {
        m_isRead[i] = true;
        return &m_columns[i];
      }
    return nullptr;
  }

  const infomap_column& get(const char* name)
  {
    const auto* column = find(name);
    if (column == nullptr)
      throw std::runtime_error(std::string("Table \"") + m_name + "\" needs the column \"" + name + "\"");
    return *column;
  }

  template <typename T>
  static T one(const std::vector<T>& values, const char* name)
  {
    if (values.size() != 1)
      throw std::runtime_error(std::string("\"") + name + "\" needs one value");
    return values[0];
  }

  const char* m_name;
  const infomap_column* m_columns;
  std::size_t m_size;
  std::vector<bool> m_isRead;
  Rows m_rows = allRows();
};

[[noreturn]] void refuseTable(const std::string& table) { throw std::runtime_error("There is no table \"" + table + "\" here"); }

// ===================================================
// Input
// ===================================================

void putInNetwork(Network& network, const std::string& table, Table& in, const Answer& answer)
{
  if (table == "links") {
    in.inParts([&] {
      const auto source = in.ids("source_id"), target = in.ids("target_id");
      const auto weight = in.weights(source.size());
      in.done();
      addLinks(network, source, target, weight);
    });
  } else if (table == "removed_links") {
    const auto source = in.ids("source_id"), target = in.ids("target_id");
    in.done();
    std::vector<char> removed;
    for (std::size_t i = 0; i < source.size() && i < target.size(); ++i)
      removed.push_back(network.removeLink(source[i], target[i]) ? 1 : 0);
    answer("removed", removed);
  } else if (table == "nodes") {
    const auto id = in.ids("node_id");
    const auto name = in.has("name") ? in.texts("name") : Names();
    const auto weight = in.has("weight") ? in.numbers("weight") : Numbers();
    in.done();
    if (in.has("name") && in.has("weight"))
      addNodes(network, id, name, weight);
    else if (in.has("name"))
      addNodes(network, id, name);
    else if (in.has("weight"))
      addNodes(network, id, weight);
    else
      addNodes(network, id);
  } else if (table == "state_nodes") {
    const auto id = in.ids("state_id"), node = in.ids("node_id");
    const auto name = in.has("name") ? in.texts("name") : Names();
    const auto weight = in.has("weight") ? in.numbers("weight") : Numbers();
    in.done();
    if (in.has("name") && in.has("weight"))
      addStateNodes(network, id, node, name, weight);
    else if (in.has("name"))
      addStateNodes(network, id, node, name);
    else if (in.has("weight"))
      addStateNodes(network, id, node, weight);
    else
      addStateNodes(network, id, node);
  } else if (table == "multilayer_nodes") {
    const auto state = in.ids("state_id"), layer = in.ids("layer_id"), node = in.ids("node_id");
    const auto weight = in.weights(state.size());
    const auto name = in.has("name") ? in.texts("name") : Names(state.size());
    in.done();
    if (layer.size() != state.size() || node.size() != state.size() || weight.size() != state.size() || name.size() != state.size())
      throw std::invalid_argument("stateIds, layerIds, nodeIds, and weights must have the same length");
    Ids ids;
    for (std::size_t i = 0; i < state.size(); ++i)
      ids.push_back(network.addMultilayerNode(state[i], { layer[i], node[i] }, weight[i], name[i]));
    answer("state_id", ids);
  } else if (table == "names") {
    const auto id = in.ids("node_id");
    const auto name = in.texts("name");
    in.done();
    addNames(network, id, name);
  } else if (table == "meta_data") {
    const auto id = in.ids("node_id");
    const auto meta = in.numbers("meta_data");
    in.done();
    for (std::size_t i = 0; i < id.size() && i < meta.size(); ++i)
      network.addMetaData(id[i], static_cast<int>(meta[i]));
  } else if (table == "multilayer_links") {
    in.inParts([&] {
      const auto sourceLayer = in.ids("source_layer_id"), source = in.ids("source_node_id"), targetLayer = in.ids("target_layer_id"), target = in.ids("target_node_id");
      const auto weight = in.weights(source.size());
      if (in.has("source_state_id")) {
        const auto sourceState = in.ids("source_state_id"), targetState = in.ids("target_state_id");
        in.done();
        for (std::size_t i = 0; i < source.size(); ++i)
          network.addMultilayerLink(sourceState.at(i), { sourceLayer.at(i), source[i] }, targetState.at(i), { targetLayer.at(i), target.at(i) }, weight.at(i));
      } else {
        in.done();
        addMultilayerLinks(network, sourceLayer, source, targetLayer, target, weight);
      }
    });
  } else if (table == "intra_links") {
    in.inParts([&] {
      const auto layer = in.ids("layer_id"), source = in.ids("source_node_id"), target = in.ids("target_node_id");
      const auto weight = in.weights(source.size());
      in.done();
      addMultilayerIntraLinks(network, layer, source, target, weight);
    });
  } else if (table == "inter_links") {
    in.inParts([&] {
      const auto sourceLayer = in.ids("source_layer_id"), node = in.ids("node_id"), targetLayer = in.ids("target_layer_id");
      const auto weight = in.weights(node.size());
      in.done();
      addMultilayerInterLinks(network, sourceLayer, node, targetLayer, weight);
    });
  } else if (table == "file") {
    const auto filename = in.text("filename");
    const bool accumulate = in.number("accumulate", 1) != 0;
    in.done();
    network.readInputData(filename, accumulate);
  } else if (table == "bipartite_start_id") {
    const auto id = in.ids("node_id");
    in.done();
    network.setBipartiteStartId(id.at(0));
  } else {
    refuseTable(table);
  }
}

void putInEngine(Infomap& im, const std::string& table, Table& in)
{
  if (table == "initial_partition") {
    const auto node = in.ids("node_id"), module = in.ids("module_id");
    if (in.has("layer_id")) {
      const auto layer = in.ids("layer_id");
      in.done();
      im.setMultilayerInitialPartition(layer, node, module);
    } else {
      in.done();
      im.setInitialPartition(node, module);
    }
  } else if (table == "cluster_data_is_hard") {
    im.getConfig().clusterDataIsHard = in.number("value", 0) != 0;
    in.done();
  } else {
    refuseTable(table);
  }
}

// ===================================================
// Results
// ===================================================

void giveNames(const std::map<unsigned int, std::string>& names, const Answer& answer)
{
  Ids ids;
  Names texts;
  for (const auto& entry : names) {
    ids.push_back(entry.first);
    texts.push_back(entry.second);
  }
  answer("id", ids);
  answer("name", texts);
}

void giveLinkResults(const std::vector<LinkResult>& links, const Answer& answer)
{
  Ids source, target;
  Numbers weight, flow;
  for (const auto& link : links) {
    source.push_back(link.source);
    target.push_back(link.target);
    weight.push_back(link.weight);
    flow.push_back(link.flow);
  }
  answer("source", source);
  answer("target", target);
  answer("weight", weight);
  answer("flow", flow);
}

void giveSummary(Infomap& im, const Answer& answer)
{
  const auto s = im.getSummary();
  answer("have_memory", s.have_memory);
  answer("directed", s.directed);
  answer("codelength", s.codelength);
  answer("index_codelength", s.index_codelength);
  answer("module_codelength", s.module_codelength);
  answer("one_level_codelength", s.one_level_codelength);
  answer("relative_codelength_savings", s.relative_codelength_savings);
  answer("entropy_rate", s.entropy_rate);
  answer("meta_codelength", s.meta_codelength);
  answer("meta_entropy", s.meta_entropy);
  answer("num_levels", s.num_levels);
  answer("num_top_modules", s.num_top_modules);
  answer("num_non_trivial_top_modules", s.num_non_trivial_top_modules);
  answer("num_leaf_modules", s.num_leaf_modules);
  answer("num_nodes", s.num_nodes);
  answer("num_physical_nodes", s.num_physical_nodes);
  answer("num_links", s.num_links);
  answer("flow_converged", s.flow_converged);
  answer("flow_iterations", s.flow_iterations);
  answer("flow_error", s.flow_error);
  answer("elapsed_time", s.elapsed_time);
}

// What can be asked before a run too, and costs nothing
void giveStatus(Infomap& im, const Answer& answer)
{
  const auto& config = im.getConfig();
  answer("have_modules", im.haveModules());
  answer("have_memory", config.haveMemory());
  answer("state_input", config.stateInput);
  answer("multilayer_input", config.multilayerInput);
  answer("multilayer_network", config.isMultilayerNetwork());
  answer("network_is_of_run", im.flow().isOf(im.network()));
  answer("num_leaf_nodes", im.numLeafNodes());
  answer("num_levels", im.maxTreeDepth());
  answer("num_top_modules", im.numTopModules());
  answer("num_non_trivial_top_modules", im.numNonTrivialTopModules());
  answer("codelength", im.codelength());
  answer("index_codelength", im.getIndexCodelength());
  answer("module_codelength", im.getModuleCodelength());
  answer("one_level_codelength", im.getOneLevelCodelength());
  answer("relative_codelength_savings", im.getRelativeCodelengthSavings());
  answer("meta_codelength", im.getMetaCodelength());
  answer("meta_entropy", im.getMetaCodelength(true));
  answer("elapsed_time", im.getElapsedTime().getElapsedTimeInSec());
  answer("codelengths", im.codelengths());
}

// The nodes that a walk passes, one row each
template <typename Iterator>
void giveWalk(Iterator it, unsigned int numMetaData, const Answer& answer)
{
  Ids moduleId, depth, childIndex, stateId, nodeId, layerId, childDegree, pathFlat, statesFlat, numStates;
  Numbers centrality, flow, enterFlow, exitFlow, teleportFlow, teleportWeight;
  std::vector<char> isLeafModule, isRoot;
  std::vector<Numbers> metaData(numMetaData);
  for (; !it.isEnd(); ++it) {
    const auto& node = *it.current();
    moduleId.push_back(it.moduleId());
    depth.push_back(it.depth());
    childIndex.push_back(it.childIndex());
    centrality.push_back(it.modularCentrality());
    pathFlat.insert(pathFlat.end(), it.path().begin(), it.path().end());
    stateId.push_back(node.stateId);
    nodeId.push_back(node.physicalId);
    layerId.push_back(node.layerId);
    childDegree.push_back(node.childDegree());
    isLeafModule.push_back(node.isLeafModule() ? 1 : 0);
    isRoot.push_back(node.isRoot() ? 1 : 0);
    flow.push_back(node.data.flow);
    enterFlow.push_back(node.data.enterFlow);
    exitFlow.push_back(node.data.exitFlow);
    teleportFlow.push_back(node.data.teleportFlow);
    teleportWeight.push_back(node.data.teleportWeight);
    statesFlat.insert(statesFlat.end(), node.stateNodes().begin(), node.stateNodes().end());
    numStates.push_back(static_cast<unsigned int>(node.stateNodes().size()));
    for (unsigned int i = 0; i < numMetaData; ++i)
      metaData[i].push_back(node.getMetaData(i));
  }
  answer("module_id", moduleId);
  answer("depth", depth);
  answer("child_index", childIndex);
  answer("modular_centrality", centrality);
  answer("path_flat", pathFlat); // As many as the depth of each
  answer("state_id", stateId);
  answer("node_id", nodeId);
  answer("layer_id", layerId);
  answer("child_degree", childDegree);
  answer("is_leaf_module", isLeafModule);
  answer("is_root", isRoot);
  answer("flow", flow);
  answer("enter_flow", enterFlow);
  answer("exit_flow", exitFlow);
  answer("teleport_flow", teleportFlow);
  answer("teleport_weight", teleportWeight);
  answer("state_nodes_flat", statesFlat);
  answer("num_state_nodes", numStates);
  for (unsigned int i = 0; i < numMetaData; ++i)
    answer(("meta_data_" + std::to_string(i)).c_str(), metaData[i]);
}

void giveTree(Infomap& im, Table& in, const Answer& answer)
{
  const auto of = in.text("of");
  const int level = static_cast<int>(in.number("level", 1));
  const bool physical = in.number("physical", 0) != 0;
  in.done();
  const auto numMetaData = im.getConfig().numMetaDataDimensions;
  if (of == "leaf_modules")
    giveWalk(im.iterLeafModules(level), numMetaData, answer);
  else if (of == "leaf_nodes" && physical)
    giveWalk(im.iterLeafNodesPhysical(level), numMetaData, answer);
  else if (of == "leaf_nodes")
    giveWalk(im.iterLeafNodes(level), numMetaData, answer);
  else if (physical)
    giveWalk(im.iterTreePhysical(level), numMetaData, answer);
  else
    giveWalk(im.iterTree(level), numMetaData, answer);
}

void giveFile(Infomap& im, Table& in, const Answer& answer)
{
  const auto format = in.text("format"), filename = in.text("filename");
  const bool states = in.number("states", 0) != 0, flow = in.number("flow", 0) != 0;
  const int level = static_cast<int>(in.number("level", 1));
  in.done();
  std::string written = filename;
  if (format == "tree")
    written = im.writeTree(filename, states);
  else if (format == "ftree")
    written = im.writeFlowTree(filename, states);
  else if (format == "newick")
    written = im.writeNewickTree(filename, states);
  else if (format == "json")
    written = im.writeJsonTree(filename, states);
  else if (format == "csv")
    written = im.writeCsvTree(filename, states);
  else if (format == "clu")
    written = im.writeClu(filename, states, level);
  else if (format == "states")
    im.writeStateNetwork(filename);
  else if (format == "network")
    im.writePajekNetwork(filename, flow);
  else
    throw std::runtime_error("There is no output format \"" + format + "\"");
  answer("filename", written);
}

void getFromEngine(Infomap& im, const std::string& table, Table& in, const Answer& answer)
{
  const auto flag = [&in](const char* name) { return in.number(name, 0) != 0; };
  const auto level = [&in] { return static_cast<int>(in.number("level", 1)); };

  if (table == "status") {
    in.done();
    giveStatus(im, answer);
  } else if (table == "summary") {
    in.done();
    giveSummary(im, answer);
    answer("codelengths", im.codelengths());
  } else if (table == "entropy_rate") {
    in.done();
    answer("entropy_rate", im.getEntropyRate());
    answer("max_entropy", im.getMaxEntropy());
  } else if (table == "nodes") {
    const auto nodes = im.getNodeData(level(), flag("states"));
    in.done();
    forEachColumn(nodes, answer);
  } else if (table == "links") {
    const bool flow = flag("flow");
    in.done();
    forEachColumn(flow ? linkFlowColumns(im.network(), im.flow()) : linkValueColumns(im.network()), answer);
  } else if (table == "link_results") {
    in.done();
    giveLinkResults(im.getLinkResults(), answer);
  } else if (table == "tree") {
    giveTree(im, in, answer);
  } else if (table == "modules") {
    const auto modules = im.getModules(level(), flag("states"));
    in.done();
    Ids id, module;
    for (const auto& entry : modules) {
      id.push_back(entry.first);
      module.push_back(entry.second);
    }
    answer("id", id);
    answer("module_id", module);
  } else if (table == "multilevel_modules") {
    const auto modules = im.getMultilevelModules(flag("states"));
    in.done();
    Ids id, size, module;
    for (const auto& entry : modules) {
      id.push_back(entry.first);
      size.push_back(static_cast<unsigned int>(entry.second.size()));
      module.insert(module.end(), entry.second.begin(), entry.second.end());
    }
    answer("id", id);
    answer("num_levels", size);
    answer("module_ids_flat", module);
  } else if (table == "effective_num_modules") {
    const double number = im.getEffectiveNumModules(level());
    in.done();
    answer("effective_num_modules", number);
  } else if (table == "names") {
    in.done();
    giveNames(im.getNames(), answer);
  } else if (table == "state_names") {
    in.done();
    giveNames(im.getStateNames(), answer);
  } else if (table == "name") {
    const auto id = in.ids("id");
    in.done();
    answer("name", im.getName(id.at(0)));
  } else if (table == "provenance") {
    in.done();
    answer("json", im.provenanceJson());
  } else if (table == "file") {
    giveFile(im, in, answer);
  } else {
    refuseTable(table);
  }
}

void getFromNetwork(Network& network, const std::string& table, Table& in, const Answer& answer)
{
  if (table == "status") {
    in.done();
    answer("num_nodes", static_cast<unsigned int>(network.numNodes()));
    answer("num_physical_nodes", static_cast<unsigned int>(network.numPhysicalNodes()));
    answer("num_links", static_cast<unsigned int>(network.numLinks()));
    answer("bipartite_start_id", static_cast<unsigned int>(network.bipartiteStartId()));
    answer("flow_model_is_set", network.config().flowModelIsSet);
    answer("have_memory_input", network.haveMemoryInput());
  } else if (table == "have_links_left_out") {
    const double threshold = in.number("weight_threshold", 0);
    const bool noSelfLinks = in.number("no_self_links", 0) != 0;
    in.done();
    answer("have_links_left_out", network.haveLinksThatAreLeftOutBy(threshold, noSelfLinks));
  } else {
    refuseTable(table);
  }
}

// ===================================================
// Errors, interrupts and the log
// ===================================================

struct Interrupt {
  infomap_interrupt ask;
  void* context;
};

bool pollInterrupt(void* data)
{
  const auto* interrupt = static_cast<const Interrupt*>(data);
  return interrupt->ask(interrupt->context) != 0;
}

#ifndef INFOMAP_R
const Interrupt* g_mainInterrupt = nullptr;

bool pollMainInterrupt(void*)
{
  return g_mainInterrupt != nullptr && g_mainInterrupt->ask != nullptr && g_mainInterrupt->ask(g_mainInterrupt->context) != 0;
}
#endif

// Hands over the lines on the thread that called, as Python and R can be called from no other. The
// lines of other threads wait for the next one there, or for the end of the call.
class FunctionLogSink : public LogSink {
public:
  explicit FunctionLogSink(infomap_log log) : m_log(log) { }

  void writeLine(unsigned int level, const std::string& line) override
  {
    if (std::this_thread::get_id() != m_callingThread.load()) {
      const std::lock_guard<std::mutex> lock(m_mutex);
      m_waiting.emplace_back(level, line);
      return;
    }
    handOverWaiting();
    m_log(level, line.c_str());
  }

  void setCallingThread() { m_callingThread.store(std::this_thread::get_id()); }

  void handOverWaiting()
  {
    std::vector<std::pair<unsigned int, std::string>> lines;
    {
      const std::lock_guard<std::mutex> lock(m_mutex);
      lines.swap(m_waiting);
    }
    for (const auto& line : lines)
      m_log(line.first, line.second.c_str());
  }

private:
  infomap_log m_log;
  std::atomic<std::thread::id> m_callingThread { std::this_thread::get_id() };
  std::mutex m_mutex;
  std::vector<std::pair<unsigned int, std::string>> m_waiting;
};

std::unique_ptr<FunctionLogSink> g_logSink;

void startLog()
{
  if (g_logSink)
    g_logSink->setCallingThread();
}

void finishLog()
{
  Log::flushSinkLines();
  if (g_logSink)
    g_logSink->handOverWaiting();
}

// No exception may leave a C function
template <typename Call>
int guarded(infomap_emit emit, void* context, Call call)
{
  const Answer answer(emit, context);
  startLog();
  try {
    call(answer);
    finishLog();
    return INFOMAP_OK;
  } catch (const InterruptionError&) {
    return INFOMAP_INTERRUPTED;
  } catch (const std::exception& e) {
    answer("error", std::string(e.what()));
  } catch (...) {
    answer("error", "Unknown error");
  }
  return INFOMAP_ERROR;
}

} // namespace

// ===================================================
// The interface
// ===================================================

infomap_handle* infomap_new_network(const char* options, infomap_emit emit, void* context)
{
  auto handle = std::make_unique<infomap_handle>();
  const int status = guarded(emit, context, [&](const Answer&) { handle->network = std::make_unique<Network>(options); });
  return status == INFOMAP_OK ? handle.release() : nullptr;
}

infomap_handle* infomap_new_engine(const char* options, infomap_handle* network, infomap_emit emit, void* context)
{
  auto handle = std::make_unique<infomap_handle>();
  const int status = guarded(emit, context, [&](const Answer&) { handle->engine = std::make_unique<Infomap>(options, *network->network); });
  return status == INFOMAP_OK ? handle.release() : nullptr;
}

void infomap_free(infomap_handle* handle) { delete handle; }

int infomap_put(infomap_handle* handle, const char* table, const infomap_column* columns, size_t num_columns, infomap_emit emit, void* context)
{
  return guarded(emit, context, [&](const Answer& answer) {
    Table in(table, columns, num_columns);
    if (handle->network)
      putInNetwork(*handle->network, table, in, answer);
    else
      putInEngine(*handle->engine, table, in);
  });
}

int infomap_add_link(infomap_handle* network, double source_id, double target_id, double weight)
{
  return guarded(nullptr, nullptr, [&](const Answer&) { network->network->addLink(toId(source_id, "source id"), toId(target_id, "target id"), weight); });
}

int infomap_run(infomap_handle* engine, const char* options, infomap_interrupt interrupt, infomap_emit emit, void* context)
{
  return guarded(emit, context, [&](const Answer&) {
    Interrupt poll { interrupt, context };
    if (interrupt != nullptr)
      engine->engine->setInterruptHandler(&pollInterrupt, &poll);
    try {
      engine->engine->run(options);
    } catch (...) {
      engine->engine->clearInterruptHandler();
      throw;
    }
    engine->engine->clearInterruptHandler();
  });
}

int infomap_get(infomap_handle* handle, const char* table, const infomap_column* columns, size_t num_columns, infomap_emit emit, void* context)
{
  if (handle == nullptr)
    return guarded(emit, context, [&](const Answer& answer) { answer("enabled_features", enabledFeatures()); });
  return guarded(emit, context, [&](const Answer& answer) {
    Table in(table, columns, num_columns);
    if (handle->network)
      getFromNetwork(*handle->network, table, in, answer);
    else
      getFromEngine(*handle->engine, table, in, answer);
  });
}

#ifdef INFOMAP_R
// The library in an R package may not write to the standard error or end the process, so errors are
// given as by the other functions, and not as an exit code
int infomap_main(const char* arguments, infomap_interrupt interrupt, infomap_emit emit, void* context)
{
  return guarded(emit, context, [&](const Answer& answer) {
    Interrupt poll { interrupt, context };
    try {
      Infomap im(Config(arguments, true));
      if (interrupt != nullptr)
        im.setInterruptHandler(&pollInterrupt, &poll);
      im.run();
    } catch (const CleanExit&) {
      // --help and the like ask for no run
    }
    answer("exit_code", 0u);
  });
}
#else
int infomap_main(const char* arguments, infomap_interrupt interrupt, infomap_emit emit, void* context)
{
  return guarded(emit, context, [&](const Answer& answer) {
    const Interrupt poll { interrupt, context };
    g_mainInterrupt = &poll;
    g_runInterruptCallback = &pollMainInterrupt;
    try {
      answer("exit_code", static_cast<unsigned int>(infomap::run(arguments)));
    } catch (...) {
      g_mainInterrupt = nullptr;
      throw;
    }
    g_mainInterrupt = nullptr;
  });
}
#endif

void infomap_set_log(infomap_log log)
{
  Log::setSink(nullptr);
  g_logSink.reset(log != nullptr ? new FunctionLogSink(log) : nullptr);
  if (g_logSink)
    Log::setSink(g_logSink.get());
}
