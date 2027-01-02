/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef JSON_NETWORK_HEADER_H_
#define JSON_NETWORK_HEADER_H_

#include "JsonFields.h"

#include <cstdint>
#include <istream>
#include <string>

namespace infomap {
namespace input {

  enum class JsonNetworkType : std::uint8_t {
    Standard,
    Bipartite,
    Multilayer,
    State
  };

  enum class JsonMultilayerMode : std::uint8_t {
    Full,
    Intra,
    IntraInter
  };

  // The fields at the root of the document, which tell how to read its arrays
  struct JsonNetworkHeader {
    std::string format;
    std::string version;
    std::string type = "standard";
    std::string multilayer = "full";
    bool hasDirected = false;
    bool directed = false;
    bool hasBipartiteStartId = false;
    unsigned int bipartiteStartId = 0;
    bool hasEdges = false;
    bool hasStates = false;
    // The first field at the root with a value of the wrong type. Reported once the
    // document is known to be in this format.
    std::string error;

    // From `type` and `multilayer`, by validate()
    JsonNetworkType networkType = JsonNetworkType::Standard;
    JsonMultilayerMode multilayerMode = JsonMultilayerMode::Full;

    // Throws if this is not a header that can be read. Notes if the document says something else
    // about the direction of its links than the run does.
    void validate(bool undirectedLinks);
  };

  enum class RootField : std::uint8_t {
    Format,
    Version,
    Type,
    Directed,
    Multilayer,
    BipartiteStartId,
    Nodes,
    States,
    Edges
  };

  // Null if the format does not know the field
  const FieldType<RootField>* findRootField(const std::string& name);

  // Reads the header without looking into the arrays, which can be long
  JsonNetworkHeader readJsonNetworkHeader(std::istream& stream);

  // Throws an error with its position if the document is not JSON
  void checkJsonSyntax(std::istream& stream);

} // namespace input
} // namespace infomap

#endif // JSON_NETWORK_HEADER_H_
