// Prototype: the R package's engine surface bound with cpp11 instead of SWIG.
// The conversion helpers, the interrupt poll and the Rprintf log sink are the
// ones interfaces/swig/Infomap.i carries for R today, moved here unchanged.

#include <cpp11.hpp>

#include "src/Infomap.h"
#include "src/io/ProgramInterface.h" // CleanExit
#include "src/utils/Log.h"

#include <R_ext/Print.h>
#include <R_ext/Utils.h>
#include <Rinternals.h>

#include <algorithm>
#include <climits>
#include <map>
#include <ostream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <vector>

using infomap::InfomapWrapper;
using Handle = cpp11::external_pointer<InfomapWrapper>;

namespace {

// ---------------------------------------------------------------- from Infomap.i

void infomapRCheckInterrupt(void*) { R_CheckUserInterrupt(); }
bool infomapHostInterruptPoll(void*) { return R_ToplevelExec(infomapRCheckInterrupt, nullptr) != TRUE; }

class RPrintStreambuf : public std::streambuf {
protected:
  int_type overflow(int_type c) override
  {
    if (c != traits_type::eof()) {
      char ch = static_cast<char>(c);
      Rprintf("%c", ch);
    }
    return c;
  }
  std::streamsize xsputn(const char* s, std::streamsize n) override
  {
    Rprintf("%.*s", static_cast<int>(n), s);
    return n;
  }
};

// Ids beyond R's integer range become NA, as as.integer() would make them.
SEXP infomapRIntegers(const std::vector<unsigned int>& values)
{
  SEXP out = Rf_allocVector(INTSXP, static_cast<R_xlen_t>(values.size()));
  int* p = INTEGER(out);
  for (std::size_t i = 0; i < values.size(); ++i)
    p[i] = values[i] > static_cast<unsigned int>(INT_MAX) ? NA_INTEGER : static_cast<int>(values[i]);
  return out;
}

SEXP infomapRDoubles(const std::vector<double>& values)
{
  SEXP out = Rf_allocVector(REALSXP, static_cast<R_xlen_t>(values.size()));
  std::copy(values.begin(), values.end(), REAL(out));
  return out;
}

class RColumns {
public:
  explicit RColumns(int numColumns)
      : m_list(Rf_protect(Rf_allocVector(VECSXP, numColumns))),
        m_names(Rf_protect(Rf_allocVector(STRSXP, numColumns))) { }

  void add(const char* name, SEXP column)
  {
    SET_VECTOR_ELT(m_list, m_size, column);
    SET_STRING_ELT(m_names, m_size, Rf_mkChar(name));
    ++m_size;
  }

  SEXP finish()
  {
    Rf_setAttrib(m_list, R_NamesSymbol, m_names);
    Rf_unprotect(2);
    return m_list;
  }

private:
  SEXP m_list;
  SEXP m_names;
  int m_size = 0;
};

template <typename Map>
SEXP infomapRNameById(SEXP out, const Map& map)
{
  Rf_protect(out);
  SEXP names = Rf_protect(Rf_allocVector(STRSXP, static_cast<R_xlen_t>(map.size())));
  R_xlen_t i = 0;
  for (const auto& entry : map)
    SET_STRING_ELT(names, i++, Rf_mkChar(std::to_string(entry.first).c_str()));
  Rf_setAttrib(out, R_NamesSymbol, names);
  Rf_unprotect(2);
  return out;
}

SEXP infomapRNamedIntegers(const std::map<unsigned int, unsigned int>& map)
{
  std::vector<unsigned int> values;
  values.reserve(map.size());
  for (const auto& entry : map)
    values.push_back(entry.second);
  return infomapRNameById(infomapRIntegers(values), map);
}

SEXP infomapRNamedIntegerVectors(const std::map<unsigned int, std::vector<unsigned int>>& map)
{
  SEXP out = Rf_protect(Rf_allocVector(VECSXP, static_cast<R_xlen_t>(map.size())));
  R_xlen_t i = 0;
  for (const auto& entry : map)
    SET_VECTOR_ELT(out, i++, infomapRIntegers(entry.second));
  Rf_unprotect(1);
  return infomapRNameById(out, map);
}

SEXP infomapRNamedStrings(const std::map<unsigned int, std::string>& map)
{
  SEXP out = Rf_protect(Rf_allocVector(STRSXP, static_cast<R_xlen_t>(map.size())));
  R_xlen_t i = 0;
  for (const auto& entry : map)
    SET_STRING_ELT(out, i++, Rf_mkCharLen(entry.second.data(), static_cast<int>(entry.second.size())));
  Rf_unprotect(1);
  return infomapRNameById(out, map);
}

// ------------------------------------------------------------------ new for cpp11

InfomapWrapper& engine(SEXP handle)
{
  Handle pointer(handle);
  if (pointer.get() == nullptr)
    throw std::runtime_error("The Infomap engine handle is no longer valid.");
  return *pointer;
}

std::vector<unsigned int> ids(const cpp11::integers& values)
{
  // Through the data pointer: cpp11's iterators carry a read buffer, and
  // copying them costs about 10 us a vector, which a one-row call notices.
  const int* first = INTEGER(values.data());
  return std::vector<unsigned int>(first, first + values.size());
}

std::vector<double> numbers(const cpp11::doubles& values)
{
  const double* first = REAL(values.data());
  return std::vector<double>(first, first + values.size());
}

std::vector<std::string> texts(const cpp11::strings& values)
{
  std::vector<std::string> out;
  out.reserve(static_cast<std::size_t>(values.size()));
  for (cpp11::r_string value : values)
    out.push_back(static_cast<std::string>(value));
  return out;
}

bool given(SEXP value) { return value != R_NilValue; }

} // namespace

// ---------------------------------------------------------------- life cycle, run

[[cpp11::register]] SEXP im_new(std::string flags) { return Handle(new InfomapWrapper(flags)); }

[[cpp11::register]] void im_init_r_logging()
{
  static RPrintStreambuf rbuf;
  static std::ostream rstream(&rbuf);
  infomap::Log::setOutputStream(rstream);
}

[[cpp11::register]] void im_run(SEXP im, std::string parameters)
{
  InfomapWrapper& self = engine(im);
  self.setInterruptHandler(&infomapHostInterruptPoll, nullptr);
  try {
    self.run(parameters);
  } catch (const infomap::InterruptionError&) {
    self.clearInterruptHandler();
    throw std::runtime_error("Infomap run interrupted.");
  } catch (...) {
    self.clearInterruptHandler();
    throw;
  }
  self.clearInterruptHandler();
}

[[cpp11::register]] int im_run_cli(std::string flags)
{
  try {
    InfomapWrapper im(infomap::Config(flags, true));
    im.setInterruptHandler(&infomapHostInterruptPoll, nullptr);
    im.run();
  } catch (const infomap::CleanExit&) {
    // --help, --version and --print-json-parameters ask for no run.
  }
  return 0;
}

[[cpp11::register]] void im_read_input_data(SEXP im, std::string filename, bool accumulate) { engine(im).readInputData(filename, accumulate); }

// ---------------------------------------------------------------------- input

[[cpp11::register]] void im_add_node(SEXP im, int id, SEXP name, SEXP weight)
{
  InfomapWrapper& self = engine(im);
  const auto nodeId = static_cast<unsigned int>(id);
  if (given(name) && given(weight))
    self.addNode(nodeId, cpp11::as_cpp<std::string>(name), cpp11::as_cpp<double>(weight));
  else if (given(name))
    self.addNode(nodeId, cpp11::as_cpp<std::string>(name));
  else if (given(weight))
    self.addNode(nodeId, cpp11::as_cpp<double>(weight));
  else
    self.addNode(nodeId);
}

[[cpp11::register]] void im_add_nodes(SEXP im, cpp11::integers nodeIds, SEXP names, SEXP weights)
{
  InfomapWrapper& self = engine(im);
  if (given(names) && given(weights))
    self.addNodes(ids(nodeIds), texts(cpp11::strings(names)), numbers(cpp11::doubles(weights)));
  else if (given(names))
    self.addNodes(ids(nodeIds), texts(cpp11::strings(names)));
  else if (given(weights))
    self.addNodes(ids(nodeIds), numbers(cpp11::doubles(weights)));
  else
    self.addNodes(ids(nodeIds));
}

[[cpp11::register]] void im_add_name(SEXP im, int id, std::string name) { engine(im).addName(static_cast<unsigned int>(id), name); }

[[cpp11::register]] void im_add_names(SEXP im, cpp11::integers nodeIds, cpp11::strings names) { engine(im).addNames(ids(nodeIds), texts(names)); }

[[cpp11::register]] void im_add_state_node(SEXP im, int id, int physId, SEXP name, SEXP weight)
{
  InfomapWrapper& self = engine(im);
  const auto stateId = static_cast<unsigned int>(id);
  const auto nodeId = static_cast<unsigned int>(physId);
  if (given(name) && given(weight))
    self.addStateNode(stateId, nodeId, cpp11::as_cpp<std::string>(name), cpp11::as_cpp<double>(weight));
  else if (given(name))
    self.addStateNode(stateId, nodeId, cpp11::as_cpp<std::string>(name));
  else if (given(weight))
    self.addStateNode(stateId, nodeId, cpp11::as_cpp<double>(weight));
  else
    self.addStateNode(stateId, nodeId);
}

[[cpp11::register]] void im_add_state_nodes(SEXP im, cpp11::integers stateIds, cpp11::integers nodeIds, SEXP names, SEXP weights)
{
  InfomapWrapper& self = engine(im);
  if (given(names) && given(weights))
    self.addStateNodes(ids(stateIds), ids(nodeIds), texts(cpp11::strings(names)), numbers(cpp11::doubles(weights)));
  else if (given(names))
    self.addStateNodes(ids(stateIds), ids(nodeIds), texts(cpp11::strings(names)));
  else if (given(weights))
    self.addStateNodes(ids(stateIds), ids(nodeIds), numbers(cpp11::doubles(weights)));
  else
    self.addStateNodes(ids(stateIds), ids(nodeIds));
}

[[cpp11::register]] void im_add_links(SEXP im, cpp11::integers sources, cpp11::integers targets, cpp11::doubles weights)
{
  engine(im).addLinks(ids(sources), ids(targets), numbers(weights));
}

[[cpp11::register]] bool im_remove_link(SEXP im, int source, int target)
{
  return engine(im).removeLink(static_cast<unsigned int>(source), static_cast<unsigned int>(target));
}

[[cpp11::register]] void im_add_meta_data(SEXP im, int nodeId, int meta) { engine(im).addMetaData(static_cast<unsigned int>(nodeId), meta); }

[[cpp11::register]] void im_add_multilayer_link(SEXP im, int layer1, int n1, int layer2, int n2, double weight)
{
  engine(im).addMultilayerLink(static_cast<unsigned int>(layer1), static_cast<unsigned int>(n1), static_cast<unsigned int>(layer2), static_cast<unsigned int>(n2), weight);
}

[[cpp11::register]] void im_add_multilayer_links(SEXP im, cpp11::integers layers1, cpp11::integers nodes1, cpp11::integers layers2, cpp11::integers nodes2, cpp11::doubles weights)
{
  engine(im).addMultilayerLinks(ids(layers1), ids(nodes1), ids(layers2), ids(nodes2), numbers(weights));
}

[[cpp11::register]] void im_add_multilayer_intra_link(SEXP im, int layer, int n1, int n2, double weight)
{
  engine(im).addMultilayerIntraLink(static_cast<unsigned int>(layer), static_cast<unsigned int>(n1), static_cast<unsigned int>(n2), weight);
}

[[cpp11::register]] void im_add_multilayer_intra_links(SEXP im, cpp11::integers layers, cpp11::integers sources, cpp11::integers targets, cpp11::doubles weights)
{
  engine(im).addMultilayerIntraLinks(ids(layers), ids(sources), ids(targets), numbers(weights));
}

[[cpp11::register]] void im_add_multilayer_inter_link(SEXP im, int layer1, int n, int layer2, double weight)
{
  engine(im).addMultilayerInterLink(static_cast<unsigned int>(layer1), static_cast<unsigned int>(n), static_cast<unsigned int>(layer2), weight);
}

[[cpp11::register]] void im_add_multilayer_inter_links(SEXP im, cpp11::integers layers1, cpp11::integers nodes, cpp11::integers layers2, cpp11::doubles weights)
{
  engine(im).addMultilayerInterLinks(ids(layers1), ids(nodes), ids(layers2), numbers(weights));
}

[[cpp11::register]] void im_set_bipartite_start_id(SEXP im, int startId) { engine(im).setBipartiteStartId(static_cast<unsigned int>(startId)); }

[[cpp11::register]] void im_set_initial_partition(SEXP im, cpp11::integers nodeIds, cpp11::integers moduleIds)
{
  engine(im).setInitialPartition(ids(nodeIds), ids(moduleIds));
}

[[cpp11::register]] void im_set_multilayer_initial_partition(SEXP im, cpp11::integers layerIds, cpp11::integers nodeIds, cpp11::integers moduleIds)
{
  engine(im).setMultilayerInitialPartition(ids(layerIds), ids(nodeIds), ids(moduleIds));
}

[[cpp11::register]] SEXP im_get_initial_partition_node_ids(SEXP im) { return infomapRIntegers(engine(im).getInitialPartitionNodeIds()); }

// --------------------------------------------------------------------- results

[[cpp11::register]] SEXP im_get_modules(SEXP im, int level, bool states) { return infomapRNamedIntegers(engine(im).getModules(level, states)); }

[[cpp11::register]] SEXP im_get_multilevel_modules(SEXP im, bool states) { return infomapRNamedIntegerVectors(engine(im).getMultilevelModules(states)); }

[[cpp11::register]] SEXP im_get_node_data(SEXP im, int level, bool states)
{
  const infomap::NodeData d = engine(im).getNodeData(level, states);
  RColumns columns(10);
  columns.add("node_id", infomapRIntegers(d.node_id));
  columns.add("state_id", infomapRIntegers(d.state_id));
  columns.add("module_id", infomapRIntegers(d.module_id));
  columns.add("flow", infomapRDoubles(d.flow));
  columns.add("depth", infomapRIntegers(d.depth));
  columns.add("layer_id", infomapRIntegers(d.layer_id));
  columns.add("child_index", infomapRIntegers(d.child_index));
  columns.add("modular_centrality", infomapRDoubles(d.modular_centrality));
  columns.add("path_flat", infomapRIntegers(d.path_flat));
  columns.add("path_len", infomapRIntegers(d.path_len));
  return columns.finish();
}

[[cpp11::register]] SEXP im_get_link_results(SEXP im)
{
  const std::vector<infomap::LinkResult> links = engine(im).getLinkResults();
  std::vector<unsigned int> source, target;
  std::vector<double> weight, flow;
  source.reserve(links.size());
  target.reserve(links.size());
  weight.reserve(links.size());
  flow.reserve(links.size());
  for (const auto& link : links) {
    source.push_back(link.source);
    target.push_back(link.target);
    weight.push_back(link.weight);
    flow.push_back(link.flow);
  }
  RColumns columns(4);
  columns.add("source", infomapRIntegers(source));
  columns.add("target", infomapRIntegers(target));
  columns.add("weight", infomapRDoubles(weight));
  columns.add("flow", infomapRDoubles(flow));
  return columns.finish();
}

[[cpp11::register]] std::string im_get_name(SEXP im, int id) { return engine(im).getName(static_cast<unsigned int>(id)); }
[[cpp11::register]] SEXP im_get_names(SEXP im) { return infomapRNamedStrings(engine(im).getNames()); }
[[cpp11::register]] SEXP im_get_state_names(SEXP im) { return infomapRNamedStrings(engine(im).getStateNames()); }

[[cpp11::register]] double im_codelength(SEXP im) { return engine(im).codelength(); }
[[cpp11::register]] SEXP im_codelengths(SEXP im) { return infomapRDoubles(engine(im).codelengths()); }
[[cpp11::register]] double im_index_codelength(SEXP im) { return engine(im).getIndexCodelength(); }
[[cpp11::register]] double im_module_codelength(SEXP im) { return engine(im).getModuleCodelength(); }
[[cpp11::register]] double im_hierarchical_codelength(SEXP im) { return engine(im).getHierarchicalCodelength(); }
[[cpp11::register]] double im_one_level_codelength(SEXP im) { return engine(im).getOneLevelCodelength(); }
[[cpp11::register]] double im_relative_codelength_savings(SEXP im) { return engine(im).getRelativeCodelengthSavings(); }
[[cpp11::register]] double im_entropy_rate(SEXP im) { return engine(im).getEntropyRate(); }
[[cpp11::register]] double im_max_entropy(SEXP im) { return engine(im).getMaxEntropy(); }
[[cpp11::register]] int im_num_top_modules(SEXP im) { return static_cast<int>(engine(im).numTopModules()); }
[[cpp11::register]] int im_num_non_trivial_top_modules(SEXP im) { return static_cast<int>(engine(im).numNonTrivialTopModules()); }
[[cpp11::register]] int im_num_levels(SEXP im) { return static_cast<int>(engine(im).numLevels()); }
[[cpp11::register]] int im_max_tree_depth(SEXP im) { return static_cast<int>(engine(im).maxTreeDepth()); }
[[cpp11::register]] int im_num_leaf_nodes(SEXP im) { return static_cast<int>(engine(im).numLeafNodes()); }

// --------------------------------------------------------------------- writers

[[cpp11::register]] std::string im_write_clu(SEXP im, std::string filename, bool states, int level) { return engine(im).writeClu(filename, states, level); }
[[cpp11::register]] std::string im_write_tree(SEXP im, std::string filename, bool states) { return engine(im).writeTree(filename, states); }
[[cpp11::register]] std::string im_write_flow_tree(SEXP im, std::string filename, bool states) { return engine(im).writeFlowTree(filename, states); }
[[cpp11::register]] std::string im_write_newick_tree(SEXP im, std::string filename, bool states) { return engine(im).writeNewickTree(filename, states); }
[[cpp11::register]] std::string im_write_json_tree(SEXP im, std::string filename, bool states) { return engine(im).writeJsonTree(filename, states); }
[[cpp11::register]] std::string im_write_csv_tree(SEXP im, std::string filename, bool states) { return engine(im).writeCsvTree(filename, states); }

// --------------------------------------------------------------------- network

[[cpp11::register]] int im_net_num_nodes(SEXP im) { return static_cast<int>(engine(im).network().numNodes()); }
[[cpp11::register]] int im_net_num_physical_nodes(SEXP im) { return static_cast<int>(engine(im).network().numPhysicalNodes()); }
[[cpp11::register]] int im_net_num_links(SEXP im) { return static_cast<int>(engine(im).network().numLinks()); }
[[cpp11::register]] bool im_net_have_memory_input(SEXP im) { return engine(im).network().haveMemoryInput(); }
[[cpp11::register]] bool im_net_have_state_node_weights(SEXP im) { return engine(im).network().haveStateNodeWeights(); }
[[cpp11::register]] int im_net_bipartite_start_id(SEXP im) { return static_cast<int>(engine(im).network().bipartiteStartId()); }
[[cpp11::register]] void im_net_write_pajek_network(SEXP im, std::string filename, bool flow) { engine(im).network().writePajekNetwork(filename, flow); }
[[cpp11::register]] void im_net_write_state_network(SEXP im, std::string filename) { engine(im).network().writeStateNetwork(filename); }
