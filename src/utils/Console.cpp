/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "Console.h"
#include "Date.h"
#include "Log.h"
#include "convert.h"
#include "format.h"
#include "formatters.h"

#include <cmath>
#include <cstdlib>
#include <ostream>
#include <utility>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace infomap {

namespace {

  bool isTerminal()
  {
#if defined(_WIN32) || defined(__EMSCRIPTEN__)
    return false;
#else
    // The same for as long as the process lives
    static const bool isCapable = [] {
      const char* term = std::getenv("TERM");
      return ::isatty(STDOUT_FILENO) && term != nullptr && std::string(term) != "dumb";
    }();
    return isCapable;
#endif
  }

  // The environment and the stream of the log can change between two lines. A log that goes
  // elsewhere than to the standard output gets no escapes, also if that is a terminal.
  bool usesAnsi()
  {
    return isTerminal() && std::getenv("NO_COLOR") == nullptr && Log::isWritingToStdout();
  }

  std::string statusLine(const std::string& label, const std::string& value)
  {
    return fmt::format(FMT_STRING("  {} {:<14}{}"), Console::bullet(), label, value);
  }

} // namespace

Console::Style Console::style()
{
  if (!usesAnsi())
    return { "", "", "", "", "", "" };
  return { "\033[0m", "\033[1m", "\033[2m", "\033[36m", "\033[32m", "\033[33m" };
}

const char* Console::bullet() { return usesAnsi() ? "•" : "-"; }

const char* Console::branch() { return usesAnsi() ? "╰─" : "  "; }

const char* Console::arrow() { return usesAnsi() ? "→" : "->"; }

std::string Console::percent(double value)
{
  if (std::abs(value) < 1e-9)
    return "0%";
  return fmt::format(FMT_STRING("{}%"), text::toFixed(value, 2));
}

void Console::section(const std::string& title)
{
  const Style s = style();
  Log::print(0, "\n{}{}{}{}\n", s.cyan, s.bold, title, s.reset);
}

void Console::metric(const std::string& label, const std::string& value)
{
  const Style s = style();
  Log::print(0, "  {}{:<30}{}{}\n", s.dim, label, s.reset, value);
}

void Console::vMetric(const std::string& label, fmt::string_view format, fmt::format_args args)
{
  metric(label, fmt::vformat(format, args));
}

void Console::status(const std::string& label, const std::string& value)
{
  Log::print(0, "{}\n", statusLine(label, value));
}

void Console::vStatus(const std::string& label, fmt::string_view format, fmt::format_args args)
{
  status(label, fmt::vformat(format, args));
}

void Console::started(const std::string& title, const Date& date)
{
  const Style s = style();
  Log::print(0, "\n{}{}{}{} started {}{}\n", s.cyan, title, s.reset, s.dim, date, s.reset);
}

void Console::done(const std::string& title, double seconds, double codelength)
{
  const Style s = style();
  Log::print(0, "\n{}Done{} {} in {:.9g}s | codelength {}\n", s.green, s.reset, title, seconds, text::toPrecision(codelength));
}

void Console::vNote(unsigned int level, fmt::string_view format, fmt::format_args args)
{
  const Style s = style();
  Log::print(level, "  {}->{} {}\n", s.dim, s.reset, fmt::vformat(format, args));
}

void Console::vWarn(unsigned int level, fmt::string_view format, fmt::format_args args)
{
  const Style s = style();
  Log::print(level, "  {}Warning:{} {}\n", s.yellow, s.reset, fmt::vformat(format, args));
}

void Console::vDetail(unsigned int level, fmt::string_view format, fmt::format_args args)
{
  const Style s = style();
  Log::print(level, "    {}{}{}\n", s.dim, fmt::vformat(format, args), s.reset);
}

Console::Progress::Progress(std::string label) : m_label(std::move(label))
{
  if (isLive())
    draw("working…");
}

Console::Progress::~Progress()
{
  // An exception can end the phase before finish(). What comes next is then not to go on the same line.
  if (m_isDrawn)
    Log::write(0, "\n");
}

bool Console::Progress::isLive()
{
  return Log::isVisible(0, 0) && usesAnsi();
}

void Console::Progress::draw(const std::string& value)
{
  // Back to the start of the line, and clear what a longer value has left at the end
  Log::print(0, "\r{}\033[K", statusLine(m_label, value));
  Log::getOutputStream().flush();
  m_isDrawn = true;
}

void Console::Progress::vUpdate(fmt::string_view format, fmt::format_args args)
{
  draw("working… " + fmt::vformat(format, args));
}

void Console::Progress::vFinish(fmt::string_view format, fmt::format_args args)
{
  const std::string line = statusLine(m_label, fmt::vformat(format, args));
  if (m_isDrawn)
    Log::print(0, "\r{}\033[K\n", line);
  else
    Log::print(0, "{}\n", line);
  m_isDrawn = false;
}

} // namespace infomap
