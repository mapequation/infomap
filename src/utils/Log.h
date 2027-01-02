/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LOG_H_
#define LOG_H_

#include "format_core.h"

#include <limits>
#include <ostream>
#include <string>

namespace infomap {

/// Receiver for complete log lines, installed with Log::setSink. Each line is
/// delivered newline-stripped, tagged with the verbosity level it was written
/// at (0 = default output, >= 1 = -v/-vv detail).
/// writeLine may be called from any thread that logs; implementations
/// synchronize themselves. Visibility filtering (silent, verbosity, thread-mute)
/// happens upstream, so the sink only ever sees lines that would have been printed.
class LogSink {
public:
  LogSink() = default;
  virtual ~LogSink() = default;
  LogSink(const LogSink&) = delete;
  LogSink& operator=(const LogSink&) = delete;
  virtual void writeLine(unsigned int level, const std::string& line) = 0;
};

/// Where the text that Infomap tells about a run goes, and who sees it. How the
/// text looks is up to Console. The settings here are those of the process.
///
/// Text is written at a level, and is visible if the verbosity is at least that.
/// Write whole lines, each with its newline: then no thread can break the line of
/// another, and a sink gets each line in one piece.
class Log {
public:
  // Mutes the calling thread until the end of the scope, an exception included. A search within
  // another search runs in one, as its log would drown that of the run. Work that is given to
  // other threads needs one in each task.
  class ScopedMute {
  public:
    ScopedMute() { ++s_threadMuteDepth; }
    ~ScopedMute() { --s_threadMuteDepth; }

    ScopedMute(const ScopedMute&) = delete;
    ScopedMute& operator=(const ScopedMute&) = delete;
  };

  static void write(unsigned int level, fmt::string_view text)
  {
    if (isVisible(level))
      writeVisible(level, text);
  }

  /// The arguments are only made into text if it is visible. Checks the format string at
  /// compile time under C++20, and when it is used before that.
  template <typename... Args>
  static void print(unsigned int level, fmt::format_string<Args...> format, Args&&... args)
  {
    if (isVisible(level))
      printVisible(level, format.get(), fmt::make_format_args(args...));
  }

  static void init(unsigned int verboseLevel, bool silent)
  {
    setVerboseLevel(verboseLevel);
    setSilent(silent);
  }

  /// Whether the verbosity is at least `level` and at most `maxLevel`, and nothing is muted
  static bool isVisible(unsigned int level = 0, unsigned int maxLevel = std::numeric_limits<unsigned int>::max())
  {
    return s_threadMuteDepth == 0 && !s_silent && s_verboseLevel >= level && s_verboseLevel <= maxLevel;
  }

  static void setVerboseLevel(unsigned int level) { s_verboseLevel = level; }

  static void setSilent(bool silent) { s_silent = silent; }

  static bool isSilent() { return s_silent; }

  static bool isThreadMuted() { return s_threadMuteDepth > 0; }

  /// Set a custom output stream for all Log output.
  /// The caller must ensure @p os outlives all subsequent logging,
  /// or remains valid until another stream is configured.
  static void setOutputStream(std::ostream& os) { s_ostream = &os; }
  static void setOutputStream(std::ostream&&) = delete;

  static std::ostream& getOutputStream();

  /// Guarantee zero output: redirect to a null sink and set silent.
  static void setNoOutput();

  /// Install a line sink that replaces stream output entirely: every visible
  /// log line is delivered to @p sink (tagged with its level) instead of the
  /// configured output stream. Pass nullptr to uninstall and restore stream
  /// output. The caller owns the sink and must keep it alive until it is
  /// uninstalled; install/uninstall must not race with a running engine.
  static void setSink(LogSink* sink) { s_sink = sink; }

  /// Whether the text goes to the standard output of the process, and not to a
  /// sink or another stream. Console asks before it uses colors and other escapes.
  static bool isWritingToStdout();

private:
  static void writeVisible(unsigned int level, fmt::string_view text);
  // In Log.cpp, so that the heavy fmt/format.h stays out of this widely included header
  static void printVisible(unsigned int level, fmt::string_view format, fmt::format_args args);

  static std::ostream* s_ostream; // Null for the standard output
  static LogSink* s_sink;
  static unsigned int s_verboseLevel;
  static bool s_silent;
  static thread_local unsigned int s_threadMuteDepth;
};

} // namespace infomap

#endif // LOG_H_
