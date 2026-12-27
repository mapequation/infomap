/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OUTPUT_PREFLIGHT_H_
#define OUTPUT_PREFLIGHT_H_

#include <cstdint>

namespace infomap {

struct Config;

// Whether the network that is read is higher-order, which decides the names of some files. The
// settings do not tell yet when the files are checked.
enum class HigherOrderInput : std::uint8_t {
  No,
  Yes
};

/**
 * Check the files that a run is to write before it writes or calculates anything. Throws an
 * InfomapError(OutputError) if one of them is a file that the run reads, or if it exists and
 * --no-overwrite is given.
 */
void preflightOutputTargets(const Config& config, HigherOrderInput higherOrder);

} // namespace infomap

#endif // OUTPUT_PREFLIGHT_H_
