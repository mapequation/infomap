/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "MemoryUsage.h"

#if defined(__APPLE__) || defined(__unix__) || defined(__unix)
#include <sys/resource.h>
#endif

namespace infomap {

unsigned long long peakRssBytes()
{
#if defined(__APPLE__) || defined(__unix__) || defined(__unix)
  struct rusage usage;
  if (getrusage(RUSAGE_SELF, &usage) != 0)
    return 0;
#if defined(__APPLE__)
  return static_cast<unsigned long long>(usage.ru_maxrss);
#else
  return static_cast<unsigned long long>(usage.ru_maxrss) * 1024ULL; // In kilobytes
#endif
#else
  return 0;
#endif
}

} // namespace infomap
