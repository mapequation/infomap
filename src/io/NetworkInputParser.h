/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef NETWORK_INPUT_PARSER_H_
#define NETWORK_INPUT_PARSER_H_

#include "InputFile.h"
#include "InputRows.h"
#include "../core/StateNetwork.h"
#include "../utils/Log.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {
namespace input {

  struct NetworkInputOptions {
    // Whether the run treats the links as undirected: only the undirected flow model.
    // undirdir has an undirected steady state but keeps every link directed as given.
    bool undirectedLinks = true;
    unsigned int matchableMultilayerIds = 0;
  };

  struct ParsedVertex {
    unsigned int id = 0;
    bool hasName = true;
    std::string name;
    bool hasWeight = false;
    double weight = 1.0;
  };

  struct ParsedLink {
    unsigned int source = 0;
    unsigned int target = 0;
    double weight = 1.0;
  };

  struct ParsedStateNode {
    StateNetwork::StateNode node;
    bool hasWeight = false;
  };

  struct ParsedMultilayerLink {
    unsigned int sourceLayer = 0;
    unsigned int sourceNode = 0;
    unsigned int targetLayer = 0;
    unsigned int targetNode = 0;
    double weight = 1.0;
  };

  struct ParsedMultilayerIntraLink {
    unsigned int layer = 0;
    unsigned int sourceNode = 0;
    unsigned int targetNode = 0;
    double weight = 1.0;
  };

  struct ParsedMultilayerInterLink {
    unsigned int sourceLayer = 0;
    unsigned int node = 0;
    unsigned int targetLayer = 0;
    double weight = 1.0;
  };

  namespace detail {

    struct ParseProgress {
      unsigned int numPhysicalNodes = 0;
      unsigned int numLinks = 0;
      unsigned int numIntraLayerLinks = 0;
      unsigned int numInterLayerLinks = 0;
      std::set<unsigned int> layers;
    };

    // Node weights feed the flow like link weights, so they get the same check as
    // StateNetwork::addLink: NaN and infinity passed here and surfaced later as a
    // degenerate-flow error, or not at all (#1437).
    inline void checkNodeWeight(double weight, const char* kind, unsigned int id, const std::string& line)
    {
      if (!std::isfinite(weight) || weight < 0)
        throw std::runtime_error(fmt::format(FMT_STRING("Node weight must be finite and non-negative, got {} for {} {} from line '{}'"), weight, kind, id, line));
    }

    // Reads the weight that may stand at `p` and says whether there is one, with
    // `weight` left as it is if the line ends there. Text that is not a number, or
    // that is glued to it, is an error: read as weight 1, or as the number it starts
    // with, a decimal comma or a column of labels gave another network than the file
    // holds, with nothing to show for it. Columns after the weight are ignored.
    inline bool parseOptionalWeight(const char* p, double& weight, const char* kind, const char* hint, const std::string& line)
    {
      skipWhitespace(p);
      if (*p == '\0' || *p == '#')
        return false;
      const char* const start = p;
      if (!parseOptionalDouble(p, weight) || !endsNumber(*p))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't read the {} weight on line '{}': '{}' is not a number. Weights are written with a decimal point, such as 1.5 or 2.5e-3.{}"), kind, line, start, hint));
      return true;
    }

    // The weight that may follow the ids of a link, 1 if the line ends there. `p` is
    // just past the last id.
    inline double parseLinkWeight(const char* p, const std::string& line)
    {
      if (!endsNumber(*p))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't read the link on line '{}': the node id before '{}' must be followed by a blank."), line, p));
      double weight = 1.0;
      parseOptionalWeight(p, weight, "link", "", line);
      return weight;
    }

    // The weight that may follow the name of a node. `p` is just past the name, or
    // past the ids if a state node has none.
    inline bool parseNodeWeight(const char* p, double& weight, const char* kind, unsigned int id, const std::string& line)
    {
      if (!parseOptionalWeight(p, weight, kind, " A name that is not a single word must be in double quotes.", line))
        return false;
      checkNodeWeight(weight, kind, id, line);
      return true;
    }

    inline ParsedLink parseLink(const std::string& line)
    {
      const char* p = line.c_str();
      ParsedLink link;
      if (!parseUnsigned(p, link.source) || !parseUnsigned(p, link.target))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse link data from line '{}': expected 'source target [weight]' with non-negative integer node ids separated by whitespace. Header rows, comma separators and node names are not supported."), line));
      link.weight = parseLinkWeight(p, line);
      return link;
    }

    inline ParsedStateNode parseStateNode(const std::string& line)
    {
      const char* p = line.c_str();
      ParsedStateNode parsed;
      if (!parseUnsigned(p, parsed.node.id) || !parseUnsigned(p, parsed.node.physicalId))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse any state node from line '{}'"), line));
      // The name may follow the id without a blank, but "1 2.5" is not physical node 2.
      if (!endsNumber(*p) && *p != '\"')
        throw std::runtime_error(fmt::format(FMT_STRING("Can't read the state node on line '{}': the physical node id before '{}' must be followed by a blank."), line, p));

      std::string name;
      const char* const afterName = readQuotedName(line, static_cast<std::size_t>(p - line.c_str()), name);
      if (afterName != nullptr) {
        parsed.node.name = std::move(name);
        p = afterName;
      }
      parsed.hasWeight = parseNodeWeight(p, parsed.node.weight, "state node", parsed.node.id, line);
      return parsed;
    }

    inline ParsedMultilayerLink parseMultilayerLink(const std::string& line)
    {
      const char* p = line.c_str();
      ParsedMultilayerLink link;
      if (!parseUnsigned(p, link.sourceLayer) || !parseUnsigned(p, link.sourceNode) || !parseUnsigned(p, link.targetLayer) || !parseUnsigned(p, link.targetNode))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse multilayer link data from line '{}'"), line));
      link.weight = parseLinkWeight(p, line);
      return link;
    }

    inline ParsedMultilayerIntraLink parseMultilayerIntraLink(const std::string& line)
    {
      const char* p = line.c_str();
      ParsedMultilayerIntraLink link;
      if (!parseUnsigned(p, link.layer) || !parseUnsigned(p, link.sourceNode) || !parseUnsigned(p, link.targetNode))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse intra-multilayer link data from line '{}'"), line));
      link.weight = parseLinkWeight(p, line);
      return link;
    }

    inline ParsedMultilayerInterLink parseMultilayerInterLink(const std::string& line)
    {
      const char* p = line.c_str();
      ParsedMultilayerInterLink link;
      if (!parseUnsigned(p, link.sourceLayer) || !parseUnsigned(p, link.node) || !parseUnsigned(p, link.targetLayer))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse inter-multilayer link data from line '{}'"), line));
      link.weight = parseLinkWeight(p, line);
      if (link.sourceLayer == link.targetLayer)
        throw std::runtime_error(fmt::format(FMT_STRING("Inter-layer link from line '{}' doesn't go between different layers."), line));
      return link;
    }

    template <typename Sink>
    std::string parseVertices(std::istream& file, Sink& sink, ParseProgress& progress)
    {
      Console::detail(1, "parsing vertices");
      RowReader rows(file);
      while (rows.next()) {
        const std::string& line = rows.line();
        std::istringstream extractor(line);
        ParsedVertex vertex;
        std::string idToken;
        if (!(extractor >> idToken))
          throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node id from line '{}'"), line));
        // Validated rather than read straight into the unsigned: `>> unsigned`
        // accepts "-2" and stores 4294967294.
        if (!io::parseNonNegativeInteger(idToken, vertex.id))
          throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node id '{}' from line '{}': expected a non-negative integer no greater than {}"), idToken, line, std::numeric_limits<unsigned int>::max()));

        std::string unquotedRest;
        const char* rest = readQuotedName(line, 0, vertex.name);
        if (rest == nullptr) {
          if (!(extractor >> vertex.name))
            throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node name from line '{}'"), line));
          std::getline(extractor, unquotedRest);
          rest = unquotedRest.c_str();
        }
        vertex.hasWeight = parseNodeWeight(rest, vertex.weight, "node", vertex.id, line);

        sink.onPhysicalNode(vertex);
        ++progress.numPhysicalNodes;
      }
      Console::detail(1, "{} physical nodes added", progress.numPhysicalNodes);
      return rows.heading();
    }

    template <typename Sink>
    std::string parseStateNodes(std::istream& file, Sink& sink)
    {
      Console::detail(1, "parsing state nodes");
      unsigned int numStateNodesFound = 0;
      RowReader rows(file);
      while (rows.next()) {
        auto stateNode = parseStateNode(rows.line());
        sink.onStateNode(stateNode);
        ++numStateNodesFound;
      }
      Console::detail(1, "{} state nodes added", numStateNodesFound);
      return rows.heading();
    }

    template <typename Sink>
    std::string parseLinks(std::istream& file, Sink& sink, ParseProgress& progress)
    {
      bool parsingLinks = false;
      RowReader rows(file);
      while (rows.next()) {
        if (!parsingLinks) {
          parsingLinks = true;
          Console::detail(1, "parsing links");
        }

        sink.onLink(parseLink(rows.line()));
        ++progress.numLinks;
      }
      if (parsingLinks)
        Console::detail(1, "{} links", progress.numLinks);
      return rows.heading();
    }

    template <typename Sink>
    std::string parseMultilayerLinks(std::istream& file, Sink& sink, const NetworkInputOptions& options, ParseProgress& progress)
    {
      Console::detail(1, "parsing multilayer links");

      if (options.matchableMultilayerIds > 0) {
        Console::detail(1, "creating matchable state ids: nodeId << (log2({}) + 1) | layerId", options.matchableMultilayerIds);
      }

      RowReader rows(file);
      while (rows.next()) {
        const auto link = parseMultilayerLink(rows.line());
        sink.onMultilayerLink(link);
        progress.layers.insert(link.sourceLayer);
        progress.layers.insert(link.targetLayer);
        if (link.sourceLayer == link.targetLayer) {
          ++progress.numIntraLayerLinks;
        } else {
          ++progress.numInterLayerLinks;
        }
      }
      Console::detail(1, "{} links in {} layers", progress.numIntraLayerLinks + progress.numInterLayerLinks, progress.layers.size());
      Console::detail(1, "{} intra-layer links", progress.numIntraLayerLinks);
      Console::detail(1, "{} inter-layer links", progress.numInterLayerLinks);
      return rows.heading();
    }

    template <typename Sink>
    std::string parseMultilayerIntraLinks(std::istream& file, Sink& sink, const NetworkInputOptions& options, ParseProgress& progress)
    {
      Console::detail(1, "parsing intra-layer links");

      if (options.matchableMultilayerIds > 0) {
        Console::detail(1, "creating matchable state ids: nodeId << (log2({}) + 1) | layerId", options.matchableMultilayerIds);
      }

      RowReader rows(file);
      while (rows.next()) {
        const auto link = parseMultilayerIntraLink(rows.line());
        sink.onMultilayerIntraLink(link);
        progress.layers.insert(link.layer);
        ++progress.numIntraLayerLinks;
      }
      Console::detail(1, "{} intra-layer links", progress.numIntraLayerLinks);
      return rows.heading();
    }

    template <typename Sink>
    std::string parseMultilayerInterLinks(std::istream& file, Sink& sink, ParseProgress& progress)
    {
      Console::detail(1, "parsing inter-layer links");
      RowReader rows(file);
      while (rows.next()) {
        const auto link = parseMultilayerInterLink(rows.line());
        sink.onMultilayerInterLink(link);
        progress.layers.insert(link.sourceLayer);
        progress.layers.insert(link.targetLayer);
        ++progress.numInterLayerLinks;
      }
      Console::detail(1, "{} inter-layer links", progress.numInterLayerLinks);
      return rows.heading();
    }

    template <typename Sink>
    std::string parseBipartiteLinks(std::istream& file, const std::string& heading, Sink& sink)
    {
      Console::detail(1, "parsing bipartite links");
      const char* p = heading.c_str();
      while (!endsNumber(*p)) // the heading word
        ++p;
      unsigned int bipartiteStartId = 0;
      if (!parseUnsigned(p, bipartiteStartId) || !endsNumber(*p))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse bipartite start id from line '{}'"), heading));

      Console::detail(1, "using bipartite start id {}", bipartiteStartId);
      sink.onBipartiteStart(bipartiteStartId);
      RowReader rows(file);
      while (rows.next()) {
        sink.onBipartiteLink(rows.line(), parseLink(rows.line()));
      }
      return rows.heading();
    }

    inline std::string ignoreSection(std::istream& file, const std::string& heading)
    {
      Console::note(0, "Ignoring unrecognized section '{}'.", heading);
      RowReader rows(file);
      while (rows.next()) {}
      return rows.heading();
    }

    template <typename Sink>
    void parseNetwork(InputFile& file, Sink& sink, const NetworkInputOptions& options)
    {
      std::istream& input = file.stream();
      ParseProgress progress;

      std::string heading = parseLinks(input, sink, progress);

      while (!heading.empty()) {
        const std::string name = io::tolower(io::firstWord(heading));
        if (name == "*vertices") {
          heading = parseVertices(input, sink, progress);
        } else if (name == "*states") {
          heading = parseStateNodes(input, sink);
        } else if (name == "*edges") {
          if (!options.undirectedLinks) {
            Log() << "\n";
            Console::note(0, "Links marked as undirected but parsed as directed.");
          }
          heading = parseLinks(input, sink, progress);
        } else if (name == "*arcs") {
          if (options.undirectedLinks) {
            Log() << "\n";
            Console::note(0, "Links marked as directed but parsed as undirected.");
          }
          heading = parseLinks(input, sink, progress);
        } else if (name == "*links") {
          heading = parseLinks(input, sink, progress);
        } else if (name == "*multilayer" || name == "*multiplex") {
          heading = parseMultilayerLinks(input, sink, options, progress);
        } else if (name == "*intra") {
          heading = parseMultilayerIntraLinks(input, sink, options, progress);
        } else if (name == "*inter") {
          heading = parseMultilayerInterLinks(input, sink, progress);
        } else if (name == "*bipartite") {
          heading = parseBipartiteLinks(input, heading, sink);
        } else if (name == "*contexts" || name == "*paths") {
          heading = ignoreSection(input, name);
        } else {
          throw std::runtime_error(fmt::format(FMT_STRING("Unrecognized heading in network file: '{}'."), name));
        }
      }

      Console::detail(1, "done");
    }

  } // namespace detail

  template <typename Sink>
  void parseNetworkInput(InputFile& file, Sink& sink, const NetworkInputOptions& options)
  {
    Console::detail(1, "parsing {} network from {}", options.undirectedLinks ? "undirected" : "directed", file.path());
    detail::parseNetwork(file, sink, options);
  }

  template <typename Sink>
  void parseNetworkInput(const std::string& filename, Sink& sink, const NetworkInputOptions& options)
  {
    InputFile file(filename);
    parseNetworkInput(file, sink, options);
  }

  template <typename Sink>
  void parseMetaDataInput(InputFile& file, Sink& sink)
  {
    const auto& filename = file.path();
    Console::detail(1, "parsing meta data from {}", filename);
    unsigned int numMetaDataColumns = 0;
    unsigned int numMetaDataRows = 0;
    detail::RowReader rows(file.stream());
    while (rows.next()) {
      const std::string& line = rows.line();
      std::istringstream extractor(line);
      unsigned int nodeId = 0;
      std::string nodeIdToken;
      if (!(extractor >> nodeIdToken))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node id from line '{}'"), line));
      if (!io::parseNonNegativeInteger(nodeIdToken, nodeId))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node id '{}' from line '{}': expected a non-negative integer no greater than {}"), nodeIdToken, line, std::numeric_limits<unsigned int>::max()));

      // Same treatment as the id above, and for the same reason: `>> unsigned`
      // takes "-1" as 4294967295, which then becomes -1 again in this vector<int>,
      // so two different files produced the same category with no complaint. The
      // upper bound is int, not unsigned, because that is what the vector holds.
      std::vector<int> metaData;
      std::string metaToken;
      while (extractor >> metaToken) {
        // An inline '#' ends the line, the same convention the link rows use
        // (parseLink stops at '#'). Reading the categories as unsigned used to give
        // this for free -- the stream failed on '#' and quietly ended the loop -- so
        // validating the tokens has to keep it explicitly or "1 2 # note" stops
        // parsing, which it did.
        const auto commentStart = metaToken.find('#');
        const bool commentFollows = commentStart != std::string::npos;
        if (commentFollows)
          metaToken.erase(commentStart);

        if (!metaToken.empty()) {
          unsigned int metaId = 0;
          if (!io::parseNonNegativeInteger(metaToken, metaId) || metaId > static_cast<unsigned int>(std::numeric_limits<int>::max()))
            throw std::runtime_error(fmt::format(FMT_STRING("Can't parse meta category '{}' from line '{}': expected a non-negative integer no greater than {}"), metaToken, line, std::numeric_limits<int>::max()));
          metaData.push_back(static_cast<int>(metaId));
        }

        if (commentFollows)
          break;
      }
      if (metaData.empty())
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse any meta data from line '{}'"), line));

      sink.onMetaData(nodeId, metaData);
      numMetaDataColumns = std::max(numMetaDataColumns, static_cast<unsigned int>(metaData.size()));
      ++numMetaDataRows;
    }
    // No records means no meta-data columns, and the run would then give every node
    // an empty meta-data vector that MetaMapEquation indexes into. A directory
    // opens as an empty stream on POSIX, so it ends up here too.
    if (numMetaDataRows == 0)
      throw std::runtime_error(fmt::format(FMT_STRING("Can't parse any meta data from '{}'. Check that the path points to a meta-data file with lines 'node_id meta_category'."), filename));
    Console::detail(1, "parsed {} columns of meta data for {} nodes", numMetaDataColumns, numMetaDataRows);
  }

  template <typename Sink>
  void parseMetaDataInput(const std::string& filename, Sink& sink)
  {
    InputFile file(filename);
    parseMetaDataInput(file, sink);
  }

} // namespace input
} // namespace infomap

#endif // NETWORK_INPUT_PARSER_H_
