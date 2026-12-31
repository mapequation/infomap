/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef JSON_TEXT_H_
#define JSON_TEXT_H_

#include <nlohmann/json.hpp>

#include <string>

namespace infomap {

// JSON has to be UTF-8, but node names and paths are the bytes the input has. Bytes that are not
// UTF-8 are written as the replacement character, where dump() on its own would throw.
inline std::string jsonText(const nlohmann::ordered_json& json)
{
  return json.dump(-1, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
}

} // namespace infomap

#endif // JSON_TEXT_H_
