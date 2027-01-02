/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "Log.h"
#include "format.h"
#ifndef INFOMAP_R
#include <iostream>
#endif
#include <algorithm>
#include <iterator>

namespace infomap {

namespace {

  void writeLines(LogSink& sink, unsigned int level, fmt::string_view text)
  {
    auto start = text.begin();
    while (start != text.end()) {
      const auto end = std::find(start, text.end(), '\n');
      sink.writeLine(level, std::string(start, end));
      start = end == text.end() ? end : std::next(end);
    }
  }

} // namespace

std::ostream* Log::s_ostream = nullptr;
LogSink* Log::s_sink = nullptr;
unsigned int Log::s_verboseLevel = 0;
bool Log::s_silent = false;
thread_local unsigned int Log::s_threadMuteDepth = 0;

void Log::writeVisible(unsigned int level, fmt::string_view text)
{
  if (s_sink != nullptr)
    writeLines(*s_sink, level, text);
  else
    getOutputStream().write(text.data(), static_cast<std::streamsize>(text.size()));
}

void Log::printVisible(unsigned int level, fmt::string_view format, fmt::format_args args)
{
  writeVisible(level, fmt::vformat(format, args));
}

std::ostream& Log::getOutputStream()
{
#ifdef INFOMAP_R
  // The R package sets a stream to the console of R when it is loaded
  return *s_ostream;
#else
  return s_ostream != nullptr ? *s_ostream : std::cout;
#endif
}

void Log::setNoOutput()
{
  // Without a buffer, a stream drops all that is written to it
  static std::ostream nullStream(nullptr);
  s_ostream = &nullStream;
  s_silent = true;
}

bool Log::isWritingToStdout()
{
#ifdef INFOMAP_R
  return false;
#else
  return s_sink == nullptr && &getOutputStream() == &std::cout;
#endif
}

} // namespace infomap
