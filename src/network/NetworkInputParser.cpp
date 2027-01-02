/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "NetworkInputParser.h"
#include "InputFile.h"
#include "InputNumbers.h"
#include "InputRows.h"
#include "NetworkSink.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infomap {
namespace input {

  namespace {

    struct ParseProgress {
      unsigned int numPhysicalNodes = 0;
      unsigned int numLinks = 0;
      unsigned int numIntraLayerLinks = 0;
      unsigned int numInterLayerLinks = 0;
      std::set<unsigned int> layers;
    };

    // Node weights feed the flow like link weights, so they get the same check as
    // StateNetwork::addLink: NaN and infinity would surface later as a
    // degenerate-flow error, or not at all.
    void checkNodeWeight(double weight, const char* kind, unsigned int id, const std::string& line)
    {
      if (!std::isfinite(weight) || weight < 0)
        throw std::runtime_error(fmt::format(FMT_STRING("Node weight must be finite and non-negative, got {} for {} {} from line '{}'"), weight, kind, id, line));
    }

    // Reads the weight that may stand at `p` and says whether there is one, with
    // `weight` left as it is if the line ends there. Text that is not a number, or
    // that is glued to it, is an error: read as weight 1, or as the number it starts
    // with, a decimal comma or a column of labels gave another network than the file
    // holds, with nothing to show for it. Columns after the weight are ignored.
    bool parseOptionalWeight(const char* p, double& weight, const char* kind, const char* hint, const std::string& line)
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
    double parseLinkWeight(const char* p, const std::string& line)
    {
      if (!endsNumber(*p))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't read the link on line '{}': the node id before '{}' must be followed by a blank."), line, p));
      double weight = 1.0;
      parseOptionalWeight(p, weight, "link", "", line);
      return weight;
    }

    // The weight that may follow the name of a node. `p` is just past the name, or
    // past the ids if a state node has none.
    bool parseNodeWeight(const char* p, double& weight, const char* kind, unsigned int id, const std::string& line)
    {
      if (!parseOptionalWeight(p, weight, kind, " A name that is not a single word must be in double quotes.", line))
        return false;
      checkNodeWeight(weight, kind, id, line);
      return true;
    }

    ParsedLink parseLink(const std::string& line)
    {
      const char* p = line.c_str();
      ParsedLink link;
      if (!parseUnsigned(p, link.source) || !parseUnsigned(p, link.target))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse link data from line '{}': expected 'source target [weight]' with non-negative integer node ids separated by whitespace. Header rows, comma separators and node names are not supported."), line));
      link.weight = parseLinkWeight(p, line);
      return link;
    }

    ParsedStateNode parseStateNode(const std::string& line)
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

    ParsedMultilayerLink parseMultilayerLink(const std::string& line)
    {
      const char* p = line.c_str();
      ParsedMultilayerLink link;
      if (!parseUnsigned(p, link.sourceLayer) || !parseUnsigned(p, link.sourceNode) || !parseUnsigned(p, link.targetLayer) || !parseUnsigned(p, link.targetNode))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse multilayer link data from line '{}'"), line));
      link.weight = parseLinkWeight(p, line);
      return link;
    }

    ParsedMultilayerIntraLink parseMultilayerIntraLink(const std::string& line)
    {
      const char* p = line.c_str();
      ParsedMultilayerIntraLink link;
      if (!parseUnsigned(p, link.layer) || !parseUnsigned(p, link.sourceNode) || !parseUnsigned(p, link.targetNode))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse intra-multilayer link data from line '{}'"), line));
      link.weight = parseLinkWeight(p, line);
      return link;
    }

    ParsedMultilayerInterLink parseMultilayerInterLink(const std::string& line)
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

    // The first word of a row as the id of a node
    unsigned int parseNodeId(std::istream& row, const std::string& line)
    {
      std::string token;
      if (!(row >> token))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node id from line '{}'"), line));
      // Not read straight into the unsigned, as that takes "-2" for 4294967294
      unsigned int id = 0;
      if (!text::parseNonNegativeInteger(token, id))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node id '{}' from line '{}': expected a non-negative integer no greater than {}"), token, line, std::numeric_limits<unsigned int>::max()));
      return id;
    }

    std::string parseVertices(std::istream& file, NetworkSink& sink, ParseProgress& progress)
    {
      Console::detail(1, "parsing vertices");
      RowReader rows(file);
      while (rows.next()) {
        const std::string& line = rows.line();
        std::istringstream extractor(line);
        ParsedVertex vertex;
        vertex.id = parseNodeId(extractor, line);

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

    std::string parseStateNodes(std::istream& file, NetworkSink& sink)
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

    std::string parseLinks(std::istream& file, NetworkSink& sink, ParseProgress& progress)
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

    void describeStateIds(const NetworkInputOptions& options)
    {
      if (options.matchableMultilayerIds > 0)
        Console::detail(1, "creating matchable state ids: nodeId << (log2({}) + 1) | layerId", options.matchableMultilayerIds);
    }

    std::string parseMultilayerLinks(std::istream& file, NetworkSink& sink, const NetworkInputOptions& options, ParseProgress& progress)
    {
      Console::detail(1, "parsing multilayer links");

      describeStateIds(options);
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

    std::string parseMultilayerIntraLinks(std::istream& file, NetworkSink& sink, const NetworkInputOptions& options, ParseProgress& progress)
    {
      Console::detail(1, "parsing intra-layer links");

      describeStateIds(options);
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

    std::string parseMultilayerInterLinks(std::istream& file, NetworkSink& sink, ParseProgress& progress)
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

    std::string parseBipartiteLinks(std::istream& file, const std::string& heading, NetworkSink& sink)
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

    std::string ignoreSection(std::istream& file, const std::string& heading)
    {
      Console::note(0, "Ignoring unrecognized section '{}'.", heading);
      RowReader rows(file);
      while (rows.next()) {}
      return rows.heading();
    }

    // The categories after the id. A '#' ends the row, as it does for a link.
    std::vector<int> parseCategories(std::istream& row, const std::string& line)
    {
      std::vector<int> metaData;
      std::string metaToken;
      while (row >> metaToken) {
        const auto commentStart = metaToken.find('#');
        const bool commentFollows = commentStart != std::string::npos;
        if (commentFollows)
          metaToken.erase(commentStart);

        if (!metaToken.empty()) {
          // Read as unsigned, so that "-1" is refused, and bounded by the int that holds it
          unsigned int metaId = 0;
          if (!text::parseNonNegativeInteger(metaToken, metaId) || metaId > static_cast<unsigned int>(std::numeric_limits<int>::max()))
            throw std::runtime_error(fmt::format(FMT_STRING("Can't parse meta category '{}' from line '{}': expected a non-negative integer no greater than {}"), metaToken, line, std::numeric_limits<int>::max()));
          metaData.push_back(static_cast<int>(metaId));
        }

        if (commentFollows)
          break;
      }
      if (metaData.empty())
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse any meta data from line '{}'"), line));
      return metaData;
    }

    // The heading of a section of the file
    enum class Heading : std::uint8_t {
      Vertices,
      States,
      Edges,
      Arcs,
      Links,
      Multilayer,
      Intra,
      Inter,
      Bipartite,
      Ignored
    };

    Heading headingOf(const std::string& name)
    {
      static const std::unordered_map<std::string, Heading> headings = {
        { "*vertices", Heading::Vertices },
        { "*states", Heading::States },
        { "*edges", Heading::Edges },
        { "*arcs", Heading::Arcs },
        { "*links", Heading::Links },
        { "*multilayer", Heading::Multilayer },
        { "*multiplex", Heading::Multilayer },
        { "*intra", Heading::Intra },
        { "*inter", Heading::Inter },
        { "*bipartite", Heading::Bipartite },
        { "*contexts", Heading::Ignored },
        { "*paths", Heading::Ignored },
      };
      const auto heading = headings.find(name);
      if (heading == headings.end())
        throw std::runtime_error(fmt::format(FMT_STRING("Unrecognized heading in network file: '{}'."), name));
      return heading->second;
    }

    void noteIfNot(bool isExpected, const char* note)
    {
      if (isExpected)
        return;
      Log::write(0, "\n");
      Console::note(0, "{}", note);
    }

    // Reads the section after a heading, and returns the heading that ends it, if any
    std::string parseSection(std::istream& input, const std::string& heading, NetworkSink& sink, const NetworkInputOptions& options, ParseProgress& progress)
    {
      const std::string name = text::tolower(text::firstWord(heading));
      switch (headingOf(name)) {
      case Heading::Vertices:
        return parseVertices(input, sink, progress);
      case Heading::States:
        return parseStateNodes(input, sink);
      case Heading::Edges:
        noteIfNot(options.undirectedLinks, "Links marked as undirected but parsed as directed.");
        return parseLinks(input, sink, progress);
      case Heading::Arcs:
        noteIfNot(!options.undirectedLinks, "Links marked as directed but parsed as undirected.");
        return parseLinks(input, sink, progress);
      case Heading::Links:
        return parseLinks(input, sink, progress);
      case Heading::Multilayer:
        return parseMultilayerLinks(input, sink, options, progress);
      case Heading::Intra:
        return parseMultilayerIntraLinks(input, sink, options, progress);
      case Heading::Inter:
        return parseMultilayerInterLinks(input, sink, progress);
      case Heading::Bipartite:
        return parseBipartiteLinks(input, heading, sink);
      case Heading::Ignored:
        return ignoreSection(input, name);
      }
      return {};
    }

  } // namespace

  void parseNetworkInput(InputFile& file, NetworkSink& sink, const NetworkInputOptions& options)
  {
    Console::detail(1, "parsing {} network from {}", options.undirectedLinks ? "undirected" : "directed", file.path());
    std::istream& input = file.stream();
    ParseProgress progress;

    std::string heading = parseLinks(input, sink, progress);

    while (!heading.empty())
      heading = parseSection(input, heading, sink, options, progress);

    Console::detail(1, "done");
  }

  void parseMetaDataInput(InputFile& file, NetworkSink& sink)
  {
    const auto& filename = file.path();
    Console::detail(1, "parsing meta data from {}", filename);
    unsigned int numMetaDataColumns = 0;
    unsigned int numMetaDataRows = 0;
    RowReader rows(file.stream());
    while (rows.next()) {
      std::istringstream row(rows.line());
      const auto nodeId = parseNodeId(row, rows.line());
      const auto metaData = parseCategories(row, rows.line());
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

} // namespace input
} // namespace infomap
