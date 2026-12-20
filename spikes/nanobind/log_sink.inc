// Reused verbatim from interfaces/swig/Infomap.i lines 445-499: Python log sink.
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
    if (!PyGILState_Check()) {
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
