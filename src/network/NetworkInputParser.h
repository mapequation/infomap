/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef NETWORK_INPUT_PARSER_H_
#define NETWORK_INPUT_PARSER_H_

#include "CsrLinks.h"
#include "LayerNodes.h"
#include "StateNetwork.h"

#include <string>

namespace infomap {

class InputFile;
class Network;

namespace input {

  // The readers check that each row can be read, and add it to the network as they go

  // Read a network in one of the text formats: a list of links, or sections with headings as in Pajek
  void parseNetworkInput(InputFile& file, Network& network);

  // Read rows of a node id and its metadata
  void parseMetaDataInput(InputFile& file, Network& network);

  // --- What the rows of a file mean for the network, in the text formats and in JSON ---

  // Of several rows for a state node, the first one counts
  void addStateNode(Network& network, const StateNetwork::StateNode& node, bool hasWeight);

  // `row` is for the error if the link does not go between the two kinds of nodes
  void addBipartiteLink(Network& network, const LinkTriple& link, const std::string& row);

  void addMultilayerLink(Network& network, LayerNode source, LayerNode target, double weight);

} // namespace input
} // namespace infomap

#endif // NETWORK_INPUT_PARSER_H_
