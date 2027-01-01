/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "convert.h"
#include "format.h"

namespace infomap {
namespace text {

  std::string toPrecision(double value, unsigned int precision)
  {
    return fmt::format(FMT_STRING("{:.{}g}"), value, precision);
  }

  std::string toFixed(double value, unsigned int numDecimals)
  {
    return fmt::format(FMT_STRING("{:.{}f}"), value, numDecimals);
  }

} // namespace text
} // namespace infomap
