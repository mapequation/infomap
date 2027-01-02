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

#include <string>
#include <utility>
#include <vector>

namespace infomap {

// The codelength with all its digits, or no text if the log is muted. A search within the search
// is muted, and a run can have one for each module, where the text would cost more than the search.
inline std::string logText(double codelength) { return Log::isVisible() ? text::toPrecision(codelength) : std::string(); }

inline double savedPercent(double codelengthBefore, double codelengthAfter)
{
  return codelengthBefore < 1e-16 ? 0.0 : (codelengthBefore - codelengthAfter) / codelengthBefore * 100;
}

// The progress line of a part of the search, which ends with how much shorter each step made the code
class SearchProgress {
public:
  explicit SearchProgress(const std::string& label) : m_progress(label) {}

  void addStep(double codelengthBefore, double codelengthAfter)
  {
    if (Log::isVisible())
      m_steps.push_back(Console::percent(savedPercent(codelengthBefore, codelengthAfter)));
  }

  template <typename... Args>
  void update(fmt::format_string<Args...> format, Args&&... args)
  {
    m_progress.update(format, std::forward<Args>(args)...);
  }

  template <typename... Args>
  void finish(fmt::format_string<Args...> format, Args&&... args)
  {
    if (Log::isVisible())
      m_progress.finish("{} {} {}", m_steps.empty() ? "0%" : text::stringify(m_steps, ", "), Console::arrow(), fmt::format(format, std::forward<Args>(args)...));
  }

private:
  Console::Progress m_progress;
  std::vector<std::string> m_steps;
};

} // namespace infomap

#endif // SEARCH_LOG_H_
