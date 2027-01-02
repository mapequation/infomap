/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOMAP_CONSOLE_H_
#define INFOMAP_CONSOLE_H_

#include "Log.h"

#include <string>
#include <utility>

namespace infomap {

class Date;

// How the log looks: section headers, key/value metrics, status bullets, live progress, and the
// notes, warnings and details between them. Log decides who sees it and where it goes. This is the
// text for people, apart from the file writers in output/.
//
// A function that takes a format string only makes text of its arguments if the line is visible,
// as the search asks for many lines that no one sees. The functions v... below do that in
// Console.cpp, so that the heavy fmt/format.h stays out of this header.
//
// The colors and symbols are for a terminal. Elsewhere, and with NO_COLOR set, the text is plain
// ASCII, which a program can search in.
class Console {
public:
  // The escapes for each style, or empty strings where there are none
  struct Style {
    const char* reset;
    const char* bold;
    const char* dim;
    const char* cyan;
    const char* green;
    const char* yellow;
  };
  static Style style();

  static const char* bullet();
  static const char* branch();
  static const char* arrow();

  static std::string percent(double value);

  static void section(const std::string& title);

  // "  Label          value", with the values in a column
  static void metric(const std::string& label, const std::string& value);

  template <typename Arg, typename... Args>
  static void metric(const std::string& label, fmt::format_string<Arg, Args...> format, Arg&& arg, Args&&... args)
  {
    if (Log::isVisible())
      vMetric(label, format.get(), fmt::make_format_args(arg, args...));
  }

  // "  * Label  value", for a step that is done
  static void status(const std::string& label, const std::string& value);

  template <typename Arg, typename... Args>
  static void status(const std::string& label, fmt::format_string<Arg, Args...> format, Arg&& arg, Args&&... args)
  {
    if (Log::isVisible())
      vStatus(label, format.get(), fmt::make_format_args(arg, args...));
  }

  // The first and last line about a trial, or another part of the run that is worth its time
  static void started(const std::string& title, const Date& date);
  static void done(const std::string& title, double seconds, double codelength);

  // "  -> ..."
  template <typename... Args>
  static void note(unsigned int level, fmt::format_string<Args...> format, Args&&... args)
  {
    if (Log::isVisible(level))
      vNote(level, format.get(), fmt::make_format_args(args...));
  }

  // "  Warning: ..."
  template <typename... Args>
  static void warn(unsigned int level, fmt::format_string<Args...> format, Args&&... args)
  {
    if (Log::isVisible(level))
      vWarn(level, format.get(), fmt::make_format_args(args...));
  }

  // What -v adds: indented below the lines above, and dimmed
  template <typename... Args>
  static void detail(unsigned int level, fmt::format_string<Args...> format, Args&&... args)
  {
    if (Log::isVisible(level))
      vDetail(level, format.get(), fmt::make_format_args(args...));
  }

  // For a detail that a higher verbosity than `maxLevel` tells in another way
  template <typename... Args>
  static void detail(unsigned int level, unsigned int maxLevel, fmt::format_string<Args...> format, Args&&... args)
  {
    if (Log::isVisible(level, maxLevel))
      vDetail(level, format.get(), fmt::make_format_args(args...));
  }

  class Progress;

private:
  static void vMetric(const std::string& label, fmt::string_view format, fmt::format_args args);
  static void vStatus(const std::string& label, fmt::string_view format, fmt::format_args args);
  static void vNote(unsigned int level, fmt::string_view format, fmt::format_args args);
  static void vWarn(unsigned int level, fmt::string_view format, fmt::format_args args);
  static void vDetail(unsigned int level, fmt::string_view format, fmt::format_args args);
};

// The status line of a long phase. On a terminal it is drawn when the phase starts and redrawn in
// place as it advances, and finish() leaves the last one. Elsewhere, and with -v, which has a line
// for each step instead, there is only the last one.
class Console::Progress {
public:
  explicit Progress(std::string label);
  Progress(const Progress&) = delete;
  Progress& operator=(const Progress&) = delete;
  ~Progress();

  template <typename... Args>
  void update(fmt::format_string<Args...> format, Args&&... args)
  {
    if (isLive())
      vUpdate(format.get(), fmt::make_format_args(args...));
  }

  template <typename... Args>
  void finish(fmt::format_string<Args...> format, Args&&... args)
  {
    if (Log::isVisible())
      vFinish(format.get(), fmt::make_format_args(args...));
  }

private:
  static bool isLive();
  void draw(const std::string& value);
  void vUpdate(fmt::string_view format, fmt::format_args args);
  void vFinish(fmt::string_view format, fmt::format_args args);

  std::string m_label;
  bool m_isDrawn = false; // The cursor is at the end of a line that is not done
};

} // namespace infomap

#endif // INFOMAP_CONSOLE_H_
