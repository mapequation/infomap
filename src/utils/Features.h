#ifndef INFOMAP_FEATURES_H
#define INFOMAP_FEATURES_H

#include "convert.h"

#include <string>
#include <vector>

namespace infomap {

inline std::vector<std::string> enabledFeatures()
{
#ifdef INFOMAP_ENABLED_FEATURES
  return text::split(INFOMAP_ENABLED_FEATURES, ',');
#else
  return {};
#endif
}

} // namespace infomap

#endif // INFOMAP_FEATURES_H
