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
#include "../utils/format.h"

#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

// A sub-search runs with the log muted, and one run can start one per module.
// Rendering text for its muted lines costs more than searching a small module, so the
// callers below only build text that a visible line will show.
inline bool isLogVisible() { return Log::isVisible(0, std::numeric_limits<int>::max()); }

inline std::string logText(double value) { return isLogVisible() ? text::toPrecision(value) : std::string(); }

// The progress line of a part of the search, which tells how much shorter each step made the code
class SearchProgress {
public:
  explicit SearchProgress(const std::string& label) : m_progress(Console().progress(label)) { m_progress.update("working…"); }

  void addStep(double codelengthBefore, double codelengthAfter)
  {
    if (isLogVisible())
      m_steps.push_back(Console::percent(codelengthBefore < 1e-16 ? 0.0 : (codelengthBefore - codelengthAfter) / codelengthBefore * 100));
  }

  // The arguments are only made into text if the line is shown
  template <typename... Args>
  void update(fmt::format_string<Args...> format, Args&&... args)
  {
    if (isLogVisible())
      m_progress.update("working… " + fmt::format(format, std::forward<Args>(args)...));
  }

  template <typename... Args>
  void finish(fmt::format_string<Args...> format, Args&&... args)
  {
    if (isLogVisible())
      m_progress.finish(fmt::format(FMT_STRING("{} {} "), m_steps.empty() ? "0%" : text::stringify(m_steps, ", "), Console::arrow()) + fmt::format(format, std::forward<Args>(args)...));
  }

private:
  Console::Progress m_progress;
  std::vector<std::string> m_steps;
};

} // namespace infomap

#endif // SEARCH_LOG_H_
