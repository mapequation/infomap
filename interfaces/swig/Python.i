// What only the Python package needs: NumPy columns in and out, the log, and the module functions.

%{
#include "src/utils/Features.h"
#include "src/utils/Log.h"

#include <Python.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Both are defined in main.cpp
namespace infomap {
int run(const std::string& flags);
extern InterruptCallback g_runInterruptCallback;
}

namespace infomap {
namespace {

class PyBufferView {
public:
  PyBufferView(PyObject* object, const char* name) : m_name(name)
  {
    if (PyObject_GetBuffer(object, &m_view, PyBUF_SIMPLE) != 0) {
      PyErr_Clear();
      throw std::runtime_error(std::string("Expected a contiguous NumPy-compatible buffer for ") + m_name);
    }
  }

  ~PyBufferView()
  {
    PyBuffer_Release(&m_view);
  }

  PyBufferView(const PyBufferView&) = delete;
  PyBufferView& operator=(const PyBufferView&) = delete;

  template <typename T>
  const T* data() const
  {
    if (m_view.len < 0 || static_cast<std::size_t>(m_view.len) % sizeof(T) != 0) {
      throw std::runtime_error(std::string("Invalid buffer size for ") + m_name);
    }
    return static_cast<const T*>(m_view.buf);
  }

  template <typename T>
  std::size_t size() const
  {
    if (m_view.len < 0 || static_cast<std::size_t>(m_view.len) % sizeof(T) != 0) {
      throw std::runtime_error(std::string("Invalid buffer size for ") + m_name);
    }
    return static_cast<std::size_t>(m_view.len) / sizeof(T);
  }

private:
  Py_buffer m_view {};
  const char* m_name;
};

template <typename T>
T readUnaligned(const char* data)
{
  T value {};
  std::memcpy(&value, data, sizeof(T));
  return value;
}

unsigned int readUnsignedId(const char* data, const std::string& kind, unsigned int itemSize, const char* name)
{
  std::uint64_t value = 0;
  if (kind == "u") {
    if (itemSize == 1) {
      value = readUnaligned<std::uint8_t>(data);
    } else if (itemSize == 2) {
      value = readUnaligned<std::uint16_t>(data);
    } else if (itemSize == 4) {
      value = readUnaligned<std::uint32_t>(data);
    } else if (itemSize == 8) {
      value = readUnaligned<std::uint64_t>(data);
    } else {
      throw std::runtime_error("Unsupported unsigned integer itemsize for NumPy link ids");
    }
  } else if (kind == "i") {
    std::int64_t signedValue = 0;
    if (itemSize == 1) {
      signedValue = readUnaligned<std::int8_t>(data);
    } else if (itemSize == 2) {
      signedValue = readUnaligned<std::int16_t>(data);
    } else if (itemSize == 4) {
      signedValue = readUnaligned<std::int32_t>(data);
    } else if (itemSize == 8) {
      signedValue = readUnaligned<std::int64_t>(data);
    } else {
      throw std::runtime_error("Unsupported signed integer itemsize for NumPy link ids");
    }
    if (signedValue < 0) {
      throw std::runtime_error(std::string("NumPy link array contains negative ") + name);
    }
    value = static_cast<std::uint64_t>(signedValue);
  } else if (kind == "f") {
    double floatValue = 0.0;
    if (itemSize == 4) {
      floatValue = readUnaligned<float>(data);
    } else if (itemSize == 8) {
      floatValue = readUnaligned<double>(data);
    } else {
      throw std::runtime_error("Unsupported floating point itemsize for NumPy link ids");
    }
    if (!std::isfinite(floatValue) || floatValue < 0.0 || floatValue > static_cast<double>(std::numeric_limits<unsigned int>::max())) {
      throw std::runtime_error(std::string("NumPy link array contains invalid ") + name);
    }
    // A cast would round an id such as 1.5 down to another node's id.
    if (floatValue != std::floor(floatValue)) {
      throw std::runtime_error(std::string("NumPy link array contains non-integer ") + name);
    }
    value = static_cast<std::uint64_t>(floatValue);
  } else {
    throw std::runtime_error("Unsupported NumPy dtype for link ids");
  }

  if (value > std::numeric_limits<unsigned int>::max()) {
    throw std::runtime_error(std::string("NumPy link array contains out-of-range ") + name);
  }
  return static_cast<unsigned int>(value);
}

double readWeight(const char* data, const std::string& kind, unsigned int itemSize)
{
  if (kind == "f") {
    if (itemSize == 4)
      return readUnaligned<float>(data);
    if (itemSize == 8)
      return readUnaligned<double>(data);
    throw std::runtime_error("Unsupported floating point itemsize for NumPy link weights");
  }
  if (kind == "u") {
    if (itemSize == 1)
      return readUnaligned<std::uint8_t>(data);
    if (itemSize == 2)
      return readUnaligned<std::uint16_t>(data);
    if (itemSize == 4)
      return readUnaligned<std::uint32_t>(data);
    if (itemSize == 8)
      return static_cast<double>(readUnaligned<std::uint64_t>(data));
    throw std::runtime_error("Unsupported unsigned integer itemsize for NumPy link weights");
  }
  if (kind == "i") {
    if (itemSize == 1)
      return readUnaligned<std::int8_t>(data);
    if (itemSize == 2)
      return readUnaligned<std::int16_t>(data);
    if (itemSize == 4)
      return readUnaligned<std::int32_t>(data);
    if (itemSize == 8)
      return static_cast<double>(readUnaligned<std::int64_t>(data));
    throw std::runtime_error("Unsupported signed integer itemsize for NumPy link weights");
  }
  throw std::runtime_error("Unsupported NumPy dtype for link weights");
}

std::size_t expectedNumpy2DBytes(std::size_t numRows, unsigned int numColumns, unsigned int itemSize)
{
  if (itemSize == 0) {
    throw std::runtime_error("Invalid NumPy itemsize for link array");
  }

  const auto rowBytes = static_cast<std::size_t>(numColumns) * itemSize;
  if (numColumns != 0 && rowBytes / numColumns != itemSize) {
    throw std::runtime_error("NumPy link array is too large");
  }

  const auto expectedBytes = numRows * rowBytes;
  if (numRows != 0 && expectedBytes / numRows != rowBytes) {
    throw std::runtime_error("NumPy link array is too large");
  }
  return expectedBytes;
}

void addLinksFromNumpy2D(Network& network, PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize)
{
  if (numColumns != 2 && numColumns != 3) {
    throw std::invalid_argument("NumPy link arrays must have 2 or 3 columns");
  }

  PyBufferView linksBuffer(links, "links");
  const auto expectedBytes = expectedNumpy2DBytes(numRows, numColumns, itemSize);
  if (linksBuffer.size<char>() != expectedBytes) {
    throw std::runtime_error("NumPy link array buffer size does not match its shape");
  }

  const auto* data = linksBuffer.data<char>();
  const auto rowStride = static_cast<std::size_t>(numColumns) * itemSize;
  for (std::size_t i = 0; i < numRows; ++i) {
    const auto* row = data + i * rowStride;
    const auto source = readUnsignedId(row, dtypeKind, itemSize, "source id");
    const auto target = readUnsignedId(row + itemSize, dtypeKind, itemSize, "target id");
    const auto weight = numColumns == 3 ? readWeight(row + 2 * itemSize, dtypeKind, itemSize) : 1.0;
    network.addLink(source, target, weight);
  }
}

void addMultilayerLinksFromNumpy2D(Network& network, PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize)
{
  if (numColumns != 4 && numColumns != 5) {
    throw std::invalid_argument("NumPy multilayer link arrays must have 4 or 5 columns");
  }

  PyBufferView linksBuffer(links, "links");
  const auto expectedBytes = expectedNumpy2DBytes(numRows, numColumns, itemSize);
  if (linksBuffer.size<char>() != expectedBytes) {
    throw std::runtime_error("NumPy multilayer link array buffer size does not match its shape");
  }

  std::vector<unsigned int> sourceLayerIds;
  std::vector<unsigned int> sourceNodeIds;
  std::vector<unsigned int> targetLayerIds;
  std::vector<unsigned int> targetNodeIds;
  std::vector<double> weights;
  sourceLayerIds.reserve(numRows);
  sourceNodeIds.reserve(numRows);
  targetLayerIds.reserve(numRows);
  targetNodeIds.reserve(numRows);
  weights.reserve(numRows);

  const auto* data = linksBuffer.data<char>();
  const auto rowStride = static_cast<std::size_t>(numColumns) * itemSize;
  for (std::size_t i = 0; i < numRows; ++i) {
    const auto* row = data + i * rowStride;
    sourceLayerIds.push_back(readUnsignedId(row, dtypeKind, itemSize, "source layer id"));
    sourceNodeIds.push_back(readUnsignedId(row + itemSize, dtypeKind, itemSize, "source node id"));
    targetLayerIds.push_back(readUnsignedId(row + 2 * itemSize, dtypeKind, itemSize, "target layer id"));
    targetNodeIds.push_back(readUnsignedId(row + 3 * itemSize, dtypeKind, itemSize, "target node id"));
    weights.push_back(numColumns == 5 ? readWeight(row + 4 * itemSize, dtypeKind, itemSize) : 1.0);
  }

  addMultilayerLinks(network, sourceLayerIds, sourceNodeIds, targetLayerIds, targetNodeIds, weights);
}

void addMultilayerIntraLinksFromNumpy2D(Network& network, PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize)
{
  if (numColumns != 3 && numColumns != 4) {
    throw std::invalid_argument("NumPy multilayer intra-link arrays must have 3 or 4 columns");
  }

  PyBufferView linksBuffer(links, "links");
  const auto expectedBytes = expectedNumpy2DBytes(numRows, numColumns, itemSize);
  if (linksBuffer.size<char>() != expectedBytes) {
    throw std::runtime_error("NumPy multilayer intra-link array buffer size does not match its shape");
  }

  std::vector<unsigned int> layerIds;
  std::vector<unsigned int> sourceNodeIds;
  std::vector<unsigned int> targetNodeIds;
  std::vector<double> weights;
  layerIds.reserve(numRows);
  sourceNodeIds.reserve(numRows);
  targetNodeIds.reserve(numRows);
  weights.reserve(numRows);

  const auto* data = linksBuffer.data<char>();
  const auto rowStride = static_cast<std::size_t>(numColumns) * itemSize;
  for (std::size_t i = 0; i < numRows; ++i) {
    const auto* row = data + i * rowStride;
    layerIds.push_back(readUnsignedId(row, dtypeKind, itemSize, "layer id"));
    sourceNodeIds.push_back(readUnsignedId(row + itemSize, dtypeKind, itemSize, "source node id"));
    targetNodeIds.push_back(readUnsignedId(row + 2 * itemSize, dtypeKind, itemSize, "target node id"));
    weights.push_back(numColumns == 4 ? readWeight(row + 3 * itemSize, dtypeKind, itemSize) : 1.0);
  }

  addMultilayerIntraLinks(network, layerIds, sourceNodeIds, targetNodeIds, weights);
}

void addMultilayerInterLinksFromNumpy2D(Network& network, PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize)
{
  if (numColumns != 3 && numColumns != 4) {
    throw std::invalid_argument("NumPy multilayer inter-link arrays must have 3 or 4 columns");
  }

  PyBufferView linksBuffer(links, "links");
  const auto expectedBytes = expectedNumpy2DBytes(numRows, numColumns, itemSize);
  if (linksBuffer.size<char>() != expectedBytes) {
    throw std::runtime_error("NumPy multilayer inter-link array buffer size does not match its shape");
  }

  std::vector<unsigned int> sourceLayerIds;
  std::vector<unsigned int> nodeIds;
  std::vector<unsigned int> targetLayerIds;
  std::vector<double> weights;
  sourceLayerIds.reserve(numRows);
  nodeIds.reserve(numRows);
  targetLayerIds.reserve(numRows);
  weights.reserve(numRows);

  const auto* data = linksBuffer.data<char>();
  const auto rowStride = static_cast<std::size_t>(numColumns) * itemSize;
  for (std::size_t i = 0; i < numRows; ++i) {
    const auto* row = data + i * rowStride;
    sourceLayerIds.push_back(readUnsignedId(row, dtypeKind, itemSize, "source layer id"));
    nodeIds.push_back(readUnsignedId(row + itemSize, dtypeKind, itemSize, "node id"));
    targetLayerIds.push_back(readUnsignedId(row + 2 * itemSize, dtypeKind, itemSize, "target layer id"));
    weights.push_back(numColumns == 4 ? readWeight(row + 3 * itemSize, dtypeKind, itemSize) : 1.0);
  }

  addMultilayerInterLinks(network, sourceLayerIds, nodeIds, targetLayerIds, weights);
}

// The values of a result column as bytes in the host's own format, which Python
// reads back into an array.array of the same C type.
template <typename T>
PyObject* columnBytes(const std::vector<T>& values)
{
  return PyBytes_FromStringAndSize(reinterpret_cast<const char*>(values.data()), static_cast<Py_ssize_t>(values.size() * sizeof(T)));
}

// A tuple of the columns, taking over their references. A column that could not
// be allocated fails the whole tuple, with Python's error set.
PyObject* columnTuple(std::initializer_list<PyObject*> columns)
{
  PyObject* tuple = PyTuple_New(static_cast<Py_ssize_t>(columns.size()));
  bool failed = tuple == nullptr;
  Py_ssize_t i = 0;
  for (PyObject* column : columns) {
    if (column == nullptr || failed) {
      failed = true;
      Py_XDECREF(column);
    } else if (PyTuple_SetItem(tuple, i++, column) != 0) {
      failed = true;
    }
  }
  if (failed) {
    Py_XDECREF(tuple);
    return nullptr;
  }
  return tuple;
}

PyObject* nodeColumns(InfomapWrapper& infomap, int level, bool states)
{
  const NodeData d = infomap.getNodeData(level, states);
  return columnTuple({
      columnBytes(d.node_id),
      columnBytes(d.state_id),
      columnBytes(d.module_id),
      columnBytes(d.flow),
      columnBytes(d.depth),
      columnBytes(d.layer_id),
      columnBytes(d.child_index),
      columnBytes(d.modular_centrality),
      columnBytes(d.path_flat),
      columnBytes(d.path_len),
  });
}

PyObject* linkColumns(InfomapWrapper& infomap, bool flow)
{
  const Network& network = infomap.network();
  std::vector<unsigned int> sources;
  std::vector<unsigned int> targets;
  std::vector<double> values;
  bool ordered = true;
  const auto addLink = [&](unsigned int s, unsigned int t, double value) {
    const auto source = network.nodeId(s);
    const auto target = network.nodeId(t);
    ordered = ordered && (sources.empty() || std::make_pair(sources.back(), targets.back()) < std::make_pair(source, target));
    sources.push_back(source);
    targets.push_back(target);
    values.push_back(value);
  };
  if (flow)
    infomap.flow().forEachLinkFlow(network, addLink);
  else
    network.forEachLink(addLink);
  if (!ordered) {
    // Links kept in factored form are not listed by id: order them as getLinks() does.
    sources.clear();
    targets.clear();
    values.clear();
    for (const auto& link : infomap.getLinks(flow)) {
      sources.push_back(link.first.first);
      targets.push_back(link.first.second);
      values.push_back(link.second);
    }
  }
  return columnTuple({ columnBytes(sources), columnBytes(targets), columnBytes(values) });
}

} // namespace
} // namespace infomap

namespace {
// PyErr_CheckSignals runs pending Python signal handlers (turns a queued SIGINT
// into KeyboardInterrupt). Needs the GIL + main thread; off the main thread it is
// a no-op, so such a run is simply non-interruptible.
bool infomapHostInterruptPoll(void*) { return PyErr_CheckSignals() != 0; }
} // namespace
%}

%include "std_map.i"

// A map becomes a dict, without a class of its own
%typemap(out, fragment="StdMapTraits") std::map<unsigned int, unsigned int>,
  std::map<unsigned int, std::vector<unsigned int>>,
  std::map<unsigned int, std::string>
  %{ $result = swig::traits_from<$1_basetype>::asdict($1); %}

// Makes it possible to use for example numpy.int64 as link weights
%begin %{
#define SWIG_PYTHON_CAST_MODE
%}

// Make the run(flags) free function (the pip `infomap` console script) poll too.
%init %{
  infomap::g_runInterruptCallback = &infomapHostInterruptPoll;
%}

%{
namespace {

// Bridges infomap::Log lines to a Python callable `callback(level, line)`.
//
// Threading contract (see issue #745): the SWIG module never releases the
// GIL, so during run() the *calling* thread holds it for the whole call and
// may enter Python directly. Lines written by other threads (OpenMP task
// threads emit -vv detail lines) must NEVER acquire the GIL — the calling
// thread waits for them at OpenMP barriers while holding it, so a worker
// blocking in PyGILState_Ensure() would deadlock. Such lines are queued
// under a mutex and drained by the next GIL-holding write, or by
// _drain_log_queue() after run() returns.
//
// The wheels build against the limited API, which has no PyGILState_Check().
// There a thread counts as holding the GIL when Python knows it: the OpenMP
// runtime creates the worker threads, so they have no thread state, and the
// calling thread has one and keeps the GIL for the whole call.
bool threadHoldsGil()
{
#ifdef Py_LIMITED_API
  return PyGILState_GetThisThreadState() != nullptr;
#else
  return PyGILState_Check() != 0;
#endif
}

class PythonLogSink : public infomap::LogSink {
public:
  explicit PythonLogSink(PyObject* callable) : m_callable(callable)
  {
    Py_INCREF(m_callable);
  }

  // Only constructed/destroyed from Python calls (GIL held).
  ~PythonLogSink() override { Py_DECREF(m_callable); }

  PythonLogSink(const PythonLogSink&) = delete;
  PythonLogSink& operator=(const PythonLogSink&) = delete;

  void writeLine(unsigned int level, const std::string& line) override
  {
    if (!threadHoldsGil()) {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_queued.emplace_back(level, line);
      return;
    }
    drainQueued();
    deliver(level, line);
  }

  void drainQueued()
  {
    // Caller must hold the GIL.
    std::vector<std::pair<unsigned int, std::string>> pending;
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      pending.swap(m_queued);
    }
    for (const auto& entry : pending)
      deliver(entry.first, entry.second);
  }

private:
  void deliver(unsigned int level, const std::string& line)
  {
    PyObject* result = PyObject_CallFunction(m_callable, "(Is)", level, line.c_str());
    if (result == nullptr) {
      // A raising log callback must not kill the engine run — same policy
      // as the logging module's own handler-error swallowing.
      PyErr_WriteUnraisable(m_callable);
      return;
    }
    Py_DECREF(result);
  }

  PyObject* m_callable;
  std::mutex m_mutex;
  std::vector<std::pair<unsigned int, std::string>> m_queued;
};

PythonLogSink* g_pythonLogSink = nullptr;

} // namespace
%}

%inline %{
namespace infomap {
// Install `callback(level, line)` as the process-global engine log sink,
// replacing stream output; pass None to uninstall and restore stream output.
// Called with the GIL held (any Python call). Must not race with a running
// engine — Log state is process-global.
void _set_log_callback(PyObject* callback)
{
  // Fail fast on a non-callable: installing it would turn every log write
  // into a swallowed PyErr_WriteUnraisable, silently disabling the log.
  if (callback != Py_None && PyCallable_Check(callback) == 0) {
    throw std::runtime_error("log callback must be callable (or None to uninstall)");
  }
  if (g_pythonLogSink != nullptr) {
    Log::setSink(nullptr);
    delete g_pythonLogSink;
    g_pythonLogSink = nullptr;
  }
  if (callback != Py_None) {
    g_pythonLogSink = new PythonLogSink(callback);
    Log::setSink(g_pythonLogSink);
  }
}

// Deliver lines queued by non-GIL-holding threads and flush the calling
// thread's trailing partial line. Call after an engine run returns.
void _drain_log_queue()
{
  Log::flushSinkLines();
  if (g_pythonLogSink != nullptr)
    g_pythonLogSink->drainQueued();
}
}
%}

%rename(_enabled_features_string) infomap::pythonEnabledFeaturesString;
%inline %{
namespace infomap {
std::string pythonEnabledFeaturesString()
{
  const auto features = enabledFeatures();
  std::string encoded;
  for (const auto& feature : features) {
    if (!encoded.empty())
      encoded += ",";
    encoded += feature;
  }
  return encoded;
}
}
%}

%insert("python") %{
def build_info():
    features = _infomap._enabled_features_string()
    enabled_features = tuple(feature for feature in features.split(",") if feature)
    return {"enabled_features": enabled_features}
%}

// run(flags) rethrows InterruptionError under AS_LIB; propagate the pending
// KeyboardInterrupt here rather than masking it with a RuntimeError.
%exception infomap::run {
  try {
    $action
  } catch (const infomap::InterruptionError&) {
    if (PyErr_Occurred()) SWIG_fail;
    SWIG_exception(SWIG_RuntimeError, "Infomap run interrupted.");
  } catch (const std::exception& e) {
    SWIG_exception(SWIG_RuntimeError, e.what());
  }
}

namespace infomap {
int run(const std::string& flags);
}

// The numbers of a run, as a dict
%{
namespace {

// Puts `value` in `dict` and gives up the reference to it. False with a Python error set.
bool addToDict(PyObject* dict, const char* name, PyObject* value)
{
  const bool added = value != nullptr && PyDict_SetItemString(dict, name, value) == 0;
  Py_XDECREF(value);
  return added;
}

PyObject* summaryDict(const infomap::ResultSummary& summary)
{
  PyObject* codelengths = PyTuple_New(static_cast<Py_ssize_t>(summary.codelengths.size()));
  if (codelengths == nullptr)
    return nullptr;
  Py_ssize_t trial = 0;
  for (const double codelength : summary.codelengths) {
    PyObject* value = PyFloat_FromDouble(codelength);
    if (value == nullptr) {
      Py_DECREF(codelengths);
      return nullptr;
    }
    PyTuple_SET_ITEM(codelengths, trial++, value);
  }
  PyObject* dict = PyDict_New();
  if (dict == nullptr) {
    Py_DECREF(codelengths);
    return nullptr;
  }
  const bool complete = addToDict(dict, "codelengths", codelengths)
      && addToDict(dict, "have_memory", PyBool_FromLong(summary.have_memory))
      && addToDict(dict, "directed", PyBool_FromLong(summary.directed))
      && addToDict(dict, "codelength", PyFloat_FromDouble(summary.codelength))
      && addToDict(dict, "index_codelength", PyFloat_FromDouble(summary.index_codelength))
      && addToDict(dict, "module_codelength", PyFloat_FromDouble(summary.module_codelength))
      && addToDict(dict, "one_level_codelength", PyFloat_FromDouble(summary.one_level_codelength))
      && addToDict(dict, "relative_codelength_savings", PyFloat_FromDouble(summary.relative_codelength_savings))
      && addToDict(dict, "entropy_rate", PyFloat_FromDouble(summary.entropy_rate))
      && addToDict(dict, "meta_codelength", PyFloat_FromDouble(summary.meta_codelength))
      && addToDict(dict, "meta_entropy", PyFloat_FromDouble(summary.meta_entropy))
      && addToDict(dict, "num_levels", PyLong_FromUnsignedLong(summary.num_levels))
      && addToDict(dict, "num_top_modules", PyLong_FromUnsignedLong(summary.num_top_modules))
      && addToDict(dict, "num_non_trivial_top_modules", PyLong_FromUnsignedLong(summary.num_non_trivial_top_modules))
      && addToDict(dict, "num_leaf_modules", PyLong_FromUnsignedLong(summary.num_leaf_modules))
      && addToDict(dict, "num_nodes", PyLong_FromUnsignedLong(summary.num_nodes))
      && addToDict(dict, "num_physical_nodes", PyLong_FromUnsignedLong(summary.num_physical_nodes))
      && addToDict(dict, "num_links", PyLong_FromUnsignedLong(summary.num_links))
      && addToDict(dict, "flow_converged", PyBool_FromLong(summary.flow_converged))
      && addToDict(dict, "flow_iterations", PyLong_FromUnsignedLong(summary.flow_iterations))
      && addToDict(dict, "flow_error", PyFloat_FromDouble(summary.flow_error))
      && addToDict(dict, "elapsed_time", PyFloat_FromDouble(summary.elapsed_time));
  if (!complete) {
    Py_DECREF(dict);
    return nullptr;
  }
  return dict;
}

} // namespace
%}
namespace infomap { struct ResultSummary; }
%typemap(out) infomap::ResultSummary { $result = summaryDict($1); }
