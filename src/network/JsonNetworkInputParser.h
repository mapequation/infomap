/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef JSON_NETWORK_INPUT_PARSER_H_
#define JSON_NETWORK_INPUT_PARSER_H_

#include "NetworkInputParser.h"

namespace infomap {
namespace input {

  // Whether the first character that is not blank is '{'
  bool looksLikeJsonNetwork(InputFile& file);

  /**
   * Read a network in the format infomap-network 1.0.
   *
   * The keys of a JSON object can come in any order, so the file is read twice: first the fields at
   * the root, which tell the type of the network, and then the nodes, states and edges. These go to
   * the sink one at a time, and the document is never held in memory.
   */
  void parseJsonNetworkInput(InputFile& file, NetworkSink& sink, const NetworkInputOptions& options);

} // namespace input
} // namespace infomap

#endif // JSON_NETWORK_INPUT_PARSER_H_
