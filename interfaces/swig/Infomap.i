%module infomap
#pragma SWIG nowarn=302,325,362,383,389,503,508,509

%include "exceptions.i"

%{
/* Includes the header in the wrapper code */
#include "src/Infomap.h"
#include "src/utils/Features.h"
#include "src/utils/Log.h"
#ifdef SWIGPYTHON
namespace infomap {
int run(const std::string& flags);
}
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
#endif
// SWIG strips namespaces, so include infomap in global namespace in wrapper code
using namespace infomap;

#ifdef SWIGPYTHON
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
  network.forEachLink([&](unsigned int s, unsigned int t, double weight, double linkFlow) {
    const auto source = network.nodeId(s);
    const auto target = network.nodeId(t);
    ordered = ordered && (sources.empty() || std::make_pair(sources.back(), targets.back()) < std::make_pair(source, target));
    sources.push_back(source);
    targets.push_back(target);
    values.push_back(flow ? linkFlow : weight);
  });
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
#endif
%}

// Makes it possible to use for example numpy.int64 as link weights
%begin %{
#define SWIG_PYTHON_CAST_MODE
%}

// --- Cooperative interruption host bridge (issue #412) ---
// run() installs a poll the core invokes only on the owner (R/Python main)
// thread; the C++ seam is %ignore'd in InfomapBase.i — this is the language glue.
%{
#if defined(SWIGR)
#include <R_ext/Utils.h>   // R_CheckUserInterrupt
#include <Rinternals.h>    // R_ToplevelExec
namespace {
// R_ToplevelExec contains R_CheckUserInterrupt's longjmp (so C++ destructors run)
// and reports a pending interrupt as a non-TRUE result. R main thread only.
// A cancel surfaces to R as a plain error (-> Rf_error), NOT an "interrupt"
// condition — handle with tryCatch(error=), not tryCatch(interrupt=).
void infomapRCheckInterrupt(void*) { R_CheckUserInterrupt(); }
bool infomapHostInterruptPoll(void*) { return R_ToplevelExec(infomapRCheckInterrupt, nullptr) != TRUE; }
} // namespace
#elif defined(SWIGPYTHON)
namespace infomap { extern InterruptCallback g_runInterruptCallback; } // defined in main.cpp
namespace {
// PyErr_CheckSignals runs pending Python signal handlers (turns a queued SIGINT
// into KeyboardInterrupt). Needs the GIL + main thread; off the main thread it is
// a no-op, so such a run is simply non-interruptible.
bool infomapHostInterruptPoll(void*) { return PyErr_CheckSignals() != 0; }
} // namespace
#endif
%}

#if defined(SWIGR) || defined(SWIGPYTHON)
%exception infomap::InfomapBase::run {
  arg1->setInterruptHandler(&infomapHostInterruptPoll, nullptr);
  try {
    $action
  } catch (const infomap::InterruptionError&) {
    arg1->clearInterruptHandler();
#if defined(SWIGPYTHON)
    // Propagate the pending KeyboardInterrupt rather than masking it.
    if (PyErr_Occurred()) SWIG_fail;
#endif
    SWIG_exception(SWIG_RuntimeError, "Infomap run interrupted.");
  } catch (const std::exception& e) {
    arg1->clearInterruptHandler();
    SWIG_exception(SWIG_RuntimeError, e.what());
  }
  arg1->clearInterruptHandler();
}
#endif

#ifdef SWIGPYTHON
// Make the run(flags) free function (the pip `infomap` console script) poll too.
%init %{
  infomap::g_runInterruptCallback = &infomapHostInterruptPoll;
%}
#endif

#ifdef SWIGR
// R-only: id-keyed std::map results become R vectors named by id, in id order
// (the helpers are in the R conversion block below). Declared before
// InfomapBase.i so they also apply to InfomapBase::getMultilevelModules, and
// the maps get no %template for R, whose typemaps would replace these.
// std_vector.i comes first so std::vector<unsigned int> below names the same
// type as the vector_uint template (and keeps its SWIG class name).
%include "std_vector.i"
// SWIG R's typemaps for character vectors (R type, overload check, coercion)
// are written for std::vector<std::basic_string<char> >, which std::string
// does not match here, so the names columns of the batch setters take them over.
%apply std::vector<std::basic_string<char> >& { const std::vector<std::string>& };
%typemap(out) std::map<unsigned int, unsigned int>
  %{ $result = infomapRNamedIntegers($1); %}
%typemap(out) std::map<unsigned int, std::vector<unsigned int>>
  %{ $result = infomapRNamedIntegerVectors($1); %}
%typemap(out) std::map<unsigned int, std::string>
  %{ $result = infomapRNamedStrings($1); %}

%typemap(rtype) std::map<unsigned int, unsigned int> "integer";
%typemap(rtype) std::map<unsigned int, std::vector<unsigned int>> "list";
%typemap(rtype) std::map<unsigned int, std::string> "character";
%typemap(scoerceout) std::map<unsigned int, unsigned int>,
  std::map<unsigned int, std::vector<unsigned int>>,
  std::map<unsigned int, std::string> %{ %}
#endif

#ifdef SWIGPYTHON
// Result maps become plain dicts, built in one C++ call. Without this they come
// back as a proxy of the C++ map, which Python reads one item per call. Bound to
// the method names, because a %template of the map type brings an out typemap of
// its own; before InfomapBase.i, which wraps InfomapBase::getMultilevelModules.
%typemap(out) std::map<unsigned int, unsigned int> getModules,
  std::map<unsigned int, std::vector<unsigned int>> getMultilevelModules,
  std::map<std::pair<unsigned int, unsigned int>, double> getLinks
  %{ $result = swig::traits_from<$1_basetype>::asdict($1); %}
%typemap(out) std::map<unsigned int, std::string> getNames,
  std::map<unsigned int, std::string> getStateNames
  %{ $result = swig::traits_from<$1_basetype>::asdict($1); %}
#endif

%include "std_string.i"
%include "Config.i"
%include "InfomapBase.i"

%include "std_map.i"
%include "std_vector.i"
%include "std_pair.i"

namespace std {
    %template(vector_uint) std::vector<unsigned int>;
    // No name: SWIG converts the names columns (Python lists, R character
    // vectors) without generating a string vector class nobody calls.
    %template() std::vector<std::string>;
#ifndef SWIGR
    %template(map_uint_uint) std::map<unsigned int, unsigned int>;
    %template(map_uint_vector_uint) std::map<unsigned int, std::vector<unsigned int>>;
    %template(map_uint_string) std::map<unsigned int, std::string>;
#endif
    %template(pair_uint_uint) std::pair<unsigned int, unsigned int>;
    %template(map_pair_uint_uint_double) std::map<std::pair<unsigned int, unsigned int>, double>;
}

#ifdef SWIGPYTHON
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
#endif

#ifdef SWIGPYTHON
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
#endif

namespace infomap {
#ifdef SWIGPYTHON
int run(const std::string& flags);
#endif
}

#ifdef SWIGR
// R's main(): a run from command-line flags, where the first positional
// argument is the network file and the second the output directory. The
// native run(flags) lives in main.cpp, which the R package does not compile,
// and the library config that Infomap(args = ) builds reads the first
// positional as the output directory (#1442). Errors reach R as errors, not
// exit codes, and an interrupt is polled as in InfomapBase::run().
%{
#include "src/config/ProgramInterface.h" // CleanExit
%}
%inline %{
namespace infomap {
int runCli(const std::string& flags)
{
  try {
    InfomapWrapper im(Config(flags, true));
    im.setInterruptHandler(&infomapHostInterruptPoll, nullptr);
    im.run();
  } catch (const CleanExit&) {
    // --help, --version and --print-json-parameters ask for no run.
  }
  return 0;
}
}
%}
#endif

%extend infomap::InfomapBase
{
    double elapsedTime()
    {
        return $self->getElapsedTime().getElapsedTimeInSec();
    }
}

#ifdef SWIGPYTHON
%extend infomap::Network
{
    void addLinksFromNumpy2D(PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize)
    {
        infomap::addLinksFromNumpy2D(*$self, links, numRows, numColumns, dtypeKind, itemSize);
    }

    void addMultilayerLinksFromNumpy2D(PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize)
    {
        infomap::addMultilayerLinksFromNumpy2D(*$self, links, numRows, numColumns, dtypeKind, itemSize);
    }

    void addMultilayerIntraLinksFromNumpy2D(PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize)
    {
        infomap::addMultilayerIntraLinksFromNumpy2D(*$self, links, numRows, numColumns, dtypeKind, itemSize);
    }

    void addMultilayerInterLinksFromNumpy2D(PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize)
    {
        infomap::addMultilayerInterLinksFromNumpy2D(*$self, links, numRows, numColumns, dtypeKind, itemSize);
    }
}

%extend infomap::InfomapWrapper
{
    PyObject* nodeColumns(int level, bool states)
    {
        return infomap::nodeColumns(*$self, level, states);
    }

    PyObject* linkColumns(bool flow)
    {
        return infomap::linkColumns(*$self, flow);
    }
}
#endif

#ifdef SWIGR
// R-only: route Infomap log output through Rprintf/REprintf so the
// optimizer's progress text appears in the R console (and obeys R's
// output buffering / sink redirection) instead of going to a null sink.
// The hook is exposed to R as `infomap::initRLogging()` and called from
// the package's .onLoad.
%{
#include "src/utils/Log.h"
#include <R_ext/Print.h>
#include <ostream>
#include <streambuf>

namespace {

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

} // namespace

namespace infomap {
void initRLogging()
{
  static RPrintStreambuf rbuf;
  static std::ostream rstream(&rbuf);
  Log::setOutputStream(rstream);
}
} // namespace infomap
%}

%inline %{
namespace infomap {
void initRLogging();
}
%}

// R-only: bulk result conversions. SWIG R has no output conversion for
// std::map or for structs (it hands R an opaque pointer, or an S4 class that
// R CMD check flags as undocumented), so the result getters return native R
// vectors here, built in one C++ call instead of one SWIG call per node.
%{
#include <climits>

namespace {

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

// A named R list filled column by column; each column is stored in the
// protected list as soon as it is built.
class RColumns {
public:
  explicit RColumns(int numColumns)
      : m_list(Rf_protect(Rf_allocVector(VECSXP, numColumns))),
        m_names(Rf_protect(Rf_allocVector(STRSXP, numColumns))) {}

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

// Names `out` by the ids (keys) of `map`, in id order; returns `out`.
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

// Id -> module map as an integer vector named by id.
SEXP infomapRNamedIntegers(const std::map<unsigned int, unsigned int>& map)
{
  std::vector<unsigned int> values;
  values.reserve(map.size());
  for (const auto& entry : map)
    values.push_back(entry.second);
  return infomapRNameById(infomapRIntegers(values), map);
}

// Id -> module path map as a list of integer vectors named by id.
SEXP infomapRNamedIntegerVectors(const std::map<unsigned int, std::vector<unsigned int>>& map)
{
  SEXP out = Rf_protect(Rf_allocVector(VECSXP, static_cast<R_xlen_t>(map.size())));
  R_xlen_t i = 0;
  for (const auto& entry : map)
    SET_VECTOR_ELT(out, i++, infomapRIntegers(entry.second));
  Rf_unprotect(1);
  return infomapRNameById(out, map);
}

// Id -> name map as a character vector named by id.
SEXP infomapRNamedStrings(const std::map<unsigned int, std::string>& map)
{
  SEXP out = Rf_protect(Rf_allocVector(STRSXP, static_cast<R_xlen_t>(map.size())));
  R_xlen_t i = 0;
  for (const auto& entry : map)
    SET_STRING_ELT(out, i++, Rf_mkCharLen(entry.second.data(), static_cast<int>(entry.second.size())));
  Rf_unprotect(1);
  return infomapRNameById(out, map);
}

} // namespace
%}

// Converted to plain R values below, so no S4 class is generated for them.
%ignore infomap::NodeData;
%ignore infomap::LinkResult;

%typemap(out) infomap::NodeData
{
  const infomap::NodeData& d = $1;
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
  $result = columns.finish();
}

%typemap(out) std::vector<infomap::LinkResult>
{
  const std::vector<infomap::LinkResult>& links = $1;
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
  $result = columns.finish();
}

%typemap(rtype) infomap::NodeData, std::vector<infomap::LinkResult> "list";
%typemap(scoerceout) infomap::NodeData, std::vector<infomap::LinkResult> %{ %}
#endif

// Python gets the numbers of a run as a dict. R reads them one by one.
%ignore infomap::ResultSummary;
#ifdef SWIGPYTHON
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
%typemap(out) infomap::ResultSummary { $result = summaryDict($1); }
#else
%ignore infomap::InfomapWrapper::getSummary;
%ignore infomap::InfomapWrapper::getEffectiveNumModules;
#endif

/* Parse the header file to generate wrappers */
%include "src/run/ResultTables.h"
%include "src/Infomap.h"
