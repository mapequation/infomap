/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SEARCH_LOG_H_
#define SEARCH_LOG_H_

#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/convert.h"

#include <limits>
#include <string>
#include <vector>

namespace infomap {

inline std::string compressionSummary(const std::vector<std::string>& compression)
{
  if (compression.empty())
    return "0%";

  return io::stringify(compression, ", ");
}

// A sub-search runs with the log muted, and one run can start one per module.
// Rendering text for its muted lines costs more than searching a small module, so the
// callers below only build text that a visible line will show.
inline bool isLogVisible() { return Log::isVisible(0, std::numeric_limits<int>::max()); }

inline std::string logText(double value) { return isLogVisible() ? io::toPrecision(value) : std::string(); }

inline std::string logPercent(double value) { return isLogVisible() ? Console::percent(value) : std::string(); }

} // namespace infomap

#endif // SEARCH_LOG_H_
