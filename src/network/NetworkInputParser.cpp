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
#include "Network.h"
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

    LinkTriple parseLink(const std::string& line)
    {
      const char* p = line.c_str();
      LinkTriple link {};
      if (!parseUnsigned(p, link.source) || !parseUnsigned(p, link.target))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse link data from line '{}': expected 'source target [weight]' with non-negative integer node ids separated by whitespace. Header rows, comma separators and node names are not supported."), line));
      link.weight = parseLinkWeight(p, line);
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

    std::string parseVertices(std::istream& file, Network& network, ParseProgress& progress)
    {
      Console::detail(1, "parsing vertices");
      RowReader rows(file);
      while (rows.next()) {
        const std::string& line = rows.line();
        std::istringstream extractor(line);
        const auto id = parseNodeId(extractor, line);

        std::string name;
        std::string unquotedRest;
        const char* rest = readQuotedName(line, 0, name);
        if (rest == nullptr) {
          if (!(extractor >> name))
            throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node name from line '{}'"), line));
          std::getline(extractor, unquotedRest);
          rest = unquotedRest.c_str();
        }
        double weight = 1.0;
        if (parseNodeWeight(rest, weight, "node", id, line))
          network.addPhysicalNode(id, weight, name);
        else
          network.addPhysicalNode(id, name);
        ++progress.numPhysicalNodes;
      }
      Console::detail(1, "{} physical nodes added", progress.numPhysicalNodes);
      return rows.heading();
    }

    std::string parseStateNodes(std::istream& file, Network& network)
    {
      Console::detail(1, "parsing state nodes");
      unsigned int numStateNodesFound = 0;
      RowReader rows(file);
      while (rows.next()) {
        const std::string& line = rows.line();
        const char* p = line.c_str();
        StateNetwork::StateNode node;
        if (!parseUnsigned(p, node.id) || !parseUnsigned(p, node.physicalId))
          throw std::runtime_error(fmt::format(FMT_STRING("Can't parse any state node from line '{}'"), line));
        // The name may follow the id without a blank, but "1 2.5" is not physical node 2.
        if (!endsNumber(*p) && *p != '\"')
          throw std::runtime_error(fmt::format(FMT_STRING("Can't read the state node on line '{}': the physical node id before '{}' must be followed by a blank."), line, p));

        std::string name;
        const char* const afterName = readQuotedName(line, static_cast<std::size_t>(p - line.c_str()), name);
        if (afterName != nullptr) {
          node.name = std::move(name);
          p = afterName;
        }
        const bool hasWeight = parseNodeWeight(p, node.weight, "state node", node.id, line);

        addStateNode(network, node, hasWeight);
        ++numStateNodesFound;
      }
      Console::detail(1, "{} state nodes added", numStateNodesFound);
      return rows.heading();
    }

    std::string parseLinks(std::istream& file, Network& network, ParseProgress& progress)
    {
      bool parsingLinks = false;
      RowReader rows(file);
      while (rows.next()) {
        if (!parsingLinks) {
          parsingLinks = true;
          Console::detail(1, "parsing links");
        }

        const auto link = parseLink(rows.line());
        network.addLink(link.source, link.target, link.weight);
        ++progress.numLinks;
      }
      if (parsingLinks)
        Console::detail(1, "{} links", progress.numLinks);
      return rows.heading();
    }

    void describeStateIds(const Network& network)
    {
      const auto largestLayerId = network.config().matchableMultilayerIds;
      if (largestLayerId > 0)
        Console::detail(1, "creating matchable state ids: nodeId << (log2({}) + 1) | layerId", largestLayerId);
    }

    std::string parseMultilayerLinks(std::istream& file, Network& network, ParseProgress& progress)
    {
      Console::detail(1, "parsing multilayer links");

      describeStateIds(network);
      RowReader rows(file);
      while (rows.next()) {
        const std::string& line = rows.line();
        const char* p = line.c_str();
        LayerNode source;
        LayerNode target;
        if (!parseUnsigned(p, source.layer) || !parseUnsigned(p, source.node) || !parseUnsigned(p, target.layer) || !parseUnsigned(p, target.node))
          throw std::runtime_error(fmt::format(FMT_STRING("Can't parse multilayer link data from line '{}'"), line));
        addMultilayerLink(network, source, target, parseLinkWeight(p, line));

        progress.layers.insert(source.layer);
        progress.layers.insert(target.layer);
        if (source.layer == target.layer) {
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

    std::string parseMultilayerIntraLinks(std::istream& file, Network& network, ParseProgress& progress)
    {
      Console::detail(1, "parsing intra-layer links");

      describeStateIds(network);
      RowReader rows(file);
      while (rows.next()) {
        const std::string& line = rows.line();
        const char* p = line.c_str();
        unsigned int layer = 0;
        unsigned int source = 0;
        unsigned int target = 0;
        if (!parseUnsigned(p, layer) || !parseUnsigned(p, source) || !parseUnsigned(p, target))
          throw std::runtime_error(fmt::format(FMT_STRING("Can't parse intra-multilayer link data from line '{}'"), line));
        network.addMultilayerIntraLink(layer, source, target, parseLinkWeight(p, line));

        progress.layers.insert(layer);
        ++progress.numIntraLayerLinks;
      }
      Console::detail(1, "{} intra-layer links", progress.numIntraLayerLinks);
      return rows.heading();
    }

    std::string parseMultilayerInterLinks(std::istream& file, Network& network, ParseProgress& progress)
    {
      Console::detail(1, "parsing inter-layer links");
      RowReader rows(file);
      while (rows.next()) {
        const std::string& line = rows.line();
        const char* p = line.c_str();
        LayerNode source;
        unsigned int targetLayer = 0;
        if (!parseUnsigned(p, source.layer) || !parseUnsigned(p, source.node) || !parseUnsigned(p, targetLayer))
          throw std::runtime_error(fmt::format(FMT_STRING("Can't parse inter-multilayer link data from line '{}'"), line));
        const double weight = parseLinkWeight(p, line);
        if (source.layer == targetLayer)
          throw std::runtime_error(fmt::format(FMT_STRING("Inter-layer link from line '{}' doesn't go between different layers."), line));
        network.addMultilayerInterLink(source, targetLayer, weight);

        progress.layers.insert(source.layer);
        progress.layers.insert(targetLayer);
        ++progress.numInterLayerLinks;
      }
      Console::detail(1, "{} inter-layer links", progress.numInterLayerLinks);
      return rows.heading();
    }

    std::string parseBipartiteLinks(std::istream& file, const std::string& heading, Network& network)
    {
      Console::detail(1, "parsing bipartite links");
      const char* p = heading.c_str();
      while (!endsNumber(*p)) // the heading word
        ++p;
      unsigned int bipartiteStartId = 0;
      if (!parseUnsigned(p, bipartiteStartId) || !endsNumber(*p))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't parse bipartite start id from line '{}'"), heading));

      Console::detail(1, "using bipartite start id {}", bipartiteStartId);
      network.setBipartiteStartId(bipartiteStartId);
      RowReader rows(file);
      while (rows.next()) {
        addBipartiteLink(network, parseLink(rows.line()), rows.line());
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
    std::string parseSection(std::istream& input, const std::string& heading, Network& network, ParseProgress& progress)
    {
      const bool undirectedLinks = network.config().isUndirectedClustering();
      const std::string name = text::tolower(text::firstWord(heading));
      switch (headingOf(name)) {
      case Heading::Vertices:
        return parseVertices(input, network, progress);
      case Heading::States:
        return parseStateNodes(input, network);
      case Heading::Edges:
        noteIfNot(undirectedLinks, "Links marked as undirected but parsed as directed.");
        return parseLinks(input, network, progress);
      case Heading::Arcs:
        noteIfNot(!undirectedLinks, "Links marked as directed but parsed as undirected.");
        return parseLinks(input, network, progress);
      case Heading::Links:
        return parseLinks(input, network, progress);
      case Heading::Multilayer:
        return parseMultilayerLinks(input, network, progress);
      case Heading::Intra:
        return parseMultilayerIntraLinks(input, network, progress);
      case Heading::Inter:
        return parseMultilayerInterLinks(input, network, progress);
      case Heading::Bipartite:
        return parseBipartiteLinks(input, heading, network);
      case Heading::Ignored:
        return ignoreSection(input, name);
      }
      return {};
    }

  } // namespace

  void parseNetworkInput(InputFile& file, Network& network)
  {
    Console::detail(1, "parsing {} network from {}", network.config().isUndirectedClustering() ? "undirected" : "directed", file.path());
    std::istream& input = file.stream();
    ParseProgress progress;

    std::string heading = parseLinks(input, network, progress);

    while (!heading.empty())
      heading = parseSection(input, heading, network, progress);

    Console::detail(1, "done");
  }

  void parseMetaDataInput(InputFile& file, Network& network)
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
      network.addMetaData(nodeId, metaData);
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

  void addStateNode(Network& network, const StateNetwork::StateNode& node, bool hasWeight)
  {
    network.setHaveHigherOrderInput();
    if (hasWeight)
      network.setHaveStateNodeWeights();
    network.addStateNode(node);
    network.addPhysicalNode(node.physicalId);
  }

  void addBipartiteLink(Network& network, const LinkTriple& link, const std::string& row)
  {
    const auto startId = network.bipartiteStartId();
    if ((link.source >= startId) == (link.target >= startId))
      throw std::runtime_error(fmt::format(FMT_STRING("Bipartite link '{}' must cross bipartite start id {}."), row, startId));
    network.addLink(link.source, link.target, link.weight);
  }

  void addMultilayerLink(Network& network, LayerNode source, LayerNode target, double weight)
  {
    if (network.config().regularized)
      throw std::runtime_error("Regularized multilayer flow requires *Intra/*Inter input; explicit *Multilayer input is not supported with --regularized.");
    network.addMultilayerLink(source, target, weight);
  }

} // namespace input
} // namespace infomap
