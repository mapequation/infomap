/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef NETWORK_INPUT_PARSER_H_
#define NETWORK_INPUT_PARSER_H_

namespace infomap {

class InputFile;

namespace input {

  class NetworkSink;

  struct NetworkInputOptions {
    // Whether the run treats the links as undirected: only the undirected flow model.
    // undirdir has an undirected steady state but keeps every link directed as given.
    bool undirectedLinks = true;
    unsigned int matchableMultilayerIds = 0;
  };

  // Read a network in one of the text formats: a list of links, or sections with headings as in Pajek
  void parseNetworkInput(InputFile& file, NetworkSink& sink, const NetworkInputOptions& options);

  // Read rows of a node id and its metadata
  void parseMetaDataInput(InputFile& file, NetworkSink& sink);

} // namespace input
} // namespace infomap

#endif // NETWORK_INPUT_PARSER_H_
