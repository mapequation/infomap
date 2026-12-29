/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef RUN_METADATA_JSON_H_
#define RUN_METADATA_JSON_H_

#include <nlohmann/json.hpp>

namespace infomap {

struct Config;
struct InputIdentity;

// The parts that the JSON documents about a run share. Apart from RunMetadata.h, as few files need
// the JSON library.

// The settings that can change the result
nlohmann::ordered_json configJson(const Config& config);

// Null if the file is not known
nlohmann::ordered_json identityJson(const InputIdentity& identity);

} // namespace infomap

#endif // RUN_METADATA_JSON_H_
