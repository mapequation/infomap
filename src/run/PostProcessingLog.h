/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef POST_PROCESSING_LOG_H_
#define POST_PROCESSING_LOG_H_

#include "../utils/Date.h"
#include "../utils/Stopwatch.h"

#include <string>

namespace infomap {

// The part of the log about what is done after the trials. It opens with the first step that changes
// the tree, or at once with -v, where the time that it takes is worth a line too.
class PostProcessingLog {
public:
  PostProcessingLog();

  void step(const char* label, const std::string& message);
  void close(double codelength);

private:
  void open();

  const Date m_startDate;
  Stopwatch m_timer = Stopwatch::started();
  bool m_isOpen = false;
};

} // namespace infomap

#endif // POST_PROCESSING_LOG_H_
