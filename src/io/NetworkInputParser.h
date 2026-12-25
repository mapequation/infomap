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
#include "../core/StateNetwork.h"
#include "../utils/Log.h"
#include "../utils/Console.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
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

    using InsensitiveStringSet = std::set<std::string, io::InsensitiveCompare>;

    struct ParseProgress {
      unsigned int numPhysicalNodes = 0;
      unsigned int numLinks = 0;
      unsigned int numIntraLayerLinks = 0;
      unsigned int numInterLayerLinks = 0;
      std::set<unsigned int> layers;
    };

    inline bool isInputWhitespace(char c)
    {
      return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
    }

    inline bool isDigit(char c)
    {
      return c >= '0' && c <= '9';
    }

    inline void skipWhitespace(const char*& p)
    {
      while (isInputWhitespace(*p)) {
        ++p;
      }
    }

    inline bool parseUnsigned(const char*& p, unsigned int& value)
    {
      skipWhitespace(p);
      if (*p == '+') {
        ++p;
      }
      if (!isDigit(*p)) {
        return false;
      }

      unsigned long long result = 0;
      const unsigned long long maxValue = std::numeric_limits<unsigned int>::max();
      do {
        result = result * 10 + static_cast<unsigned long long>(*p - '0');
        if (result > maxValue) {
          return false;
        }
        ++p;
      } while (isDigit(*p));

      value = static_cast<unsigned int>(result);
      return true;
    }

    // True if the text at `p` is `word`, in any case; `p` is then moved past it.
    inline bool skipWord(const char*& p, const char* word)
    {
      const char* q = p;
      for (; *word != '\0'; ++word, ++q) {
        if ((*q | 0x20) != *word)
          return false;
      }
      p = q;
      return true;
    }

    // Reads a number the same way under every locale and on every platform:
    //
    //   [+-] digits [. digits] [(e|E) [+-] digits]     with a digit before or after the point
    //   [+-] (inf | infinity | nan)                    in any case
    //
    // strtod is not used: it follows the locale of the process, and a program that
    // embeds Infomap may have set one that writes decimals with a comma, where
    // strtod stops at the point and reads "2.5e-3" as 2.
    //
    // The number ends where the grammar ends, so text glued to it is left for the
    // caller. With at most 15 digits the digits form an exact double, and so does
    // 10^k for k <= 22, so one multiplication or division is correctly rounded: the
    // result is the double strtod gives (Clinger's fast path). Longer numbers, and
    // any platform that may evaluate doubles in extended precision, go through a
    // stream in the classic locale, which is correctly rounded too but slow.
    inline bool parseOptionalDouble(const char*& p, double& value)
    {
      skipWhitespace(p);
      if (*p == '\0' || *p == '#') {
        return false;
      }

      const char* q = p;
      const bool negative = *q == '-';
      if (*q == '-' || *q == '+') {
        ++q;
      }
      if (q[0] == '0' && (q[1] == 'x' || q[1] == 'X'))
        throw std::runtime_error(fmt::format(FMT_STRING("Can't read the number at '{}': hexadecimal numbers are not supported."), p));

      unsigned long long digits = 0;
      int numDigits = 0;
      int numFractionDigits = 0;
      for (; isDigit(*q); ++q, ++numDigits) {
        if (numDigits < 18)
          digits = digits * 10 + static_cast<unsigned long long>(*q - '0');
      }
      if (*q == '.' && (numDigits > 0 || isDigit(q[1]))) {
        ++q;
        for (; isDigit(*q); ++q, ++numDigits, ++numFractionDigits) {
          if (numDigits < 18)
            digits = digits * 10 + static_cast<unsigned long long>(*q - '0');
        }
      }
      if (numDigits == 0) {
        if (skipWord(q, "infinity") || skipWord(q, "inf")) {
          value = negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
        } else if (skipWord(q, "nan")) {
          value = std::numeric_limits<double>::quiet_NaN();
        } else {
          return false;
        }
        p = q;
        return true;
      }

      int exponent = 0;
      if (*q == 'e' || *q == 'E') {
        const char* e = q + 1;
        const bool negativeExponent = *e == '-';
        if (*e == '-' || *e == '+') {
          ++e;
        }
        if (isDigit(*e)) {
          for (; isDigit(*e); ++e) {
            if (exponent < 100000)
              exponent = exponent * 10 + (*e - '0');
          }
          if (negativeExponent)
            exponent = -exponent;
          q = e;
        }
      }

#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
      static const double powersOfTen[] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
      const int power = exponent - numFractionDigits;
      if (numDigits <= 15 && power >= -22 && power <= 22) {
        const double magnitude = power < 0 ? static_cast<double>(digits) / powersOfTen[-power] : static_cast<double>(digits) * powersOfTen[power];
        value = negative ? -magnitude : magnitude;
        p = q;
        return true;
      }
#endif

      std::istringstream number(std::string(p, q));
      number.imbue(std::locale::classic());
      double parsed = 0.0;
      number >> parsed;
      // The text is a well-formed number, so a failure says it is out of range: the
      // stream then leaves the largest double for one too large, and zero or the
      // nearest tiny double for one too small.
      if (number.fail() && std::abs(parsed) >= std::numeric_limits<double>::max())
        parsed = negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
      value = parsed;
      p = q;
      return true;
    }

    // Node weights feed the flow like link weights, so they get the same check as
    // StateNetwork::addLink: NaN and infinity passed here and surfaced later as a
    // degenerate-flow error, or not at all (#1437).
    inline void checkNodeWeight(double weight, const char* kind, unsigned int id, const std::string& line)
    {
      if (!std::isfinite(weight) || weight < 0)
        throw std::runtime_error(fmt::format(FMT_STRING("Node weight must be finite and non-negative, got {} for {} {} from line '{}'"), weight, kind, id, line));
    }

    inline bool endsNumber(char c)
    {
      return c == '\0' || c == '#' || isInputWhitespace(c);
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

      auto nameStart = line.find_first_of('\"', static_cast<std::size_t>(p - line.c_str()));
      auto nameEnd = line.find_last_of('\"');
      if (nameStart < nameEnd) {
        parsed.node.name = std::string(line.begin() + nameStart + 1, line.begin() + nameEnd);
        p = line.c_str() + nameEnd + 1;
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

    inline InsensitiveStringSet generalValidHeadings()
    {
      return { "*vertices", "*states", "*multilayer", "*multiplex", "*intra", "*inter", "*paths", "*edges", "*arcs", "*links", "*contexts", "*bipartite" };
    }

    inline InsensitiveStringSet generalIgnoredHeadings()
    {
      return { "*contexts" };
    }

    template <typename Sink>
    std::string parseVertices(std::istream& file, const std::string&, Sink& sink, ParseProgress& progress)
    {
      Console::detail(1, "parsing vertices");
      std::string line;
      while (!std::getline(file, line).fail()) {
        if (io::isBlank(line) || line[0] == '#')
          continue;

        if (line[0] == '*')
          break;

        const std::string fullLine = line; // line is cut after a quoted name below
        std::istringstream extractor(line);
        ParsedVertex vertex;
        std::string idToken;
        if (!(extractor >> idToken))
          throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node id from line '{}'"), line));
        // Validated rather than read straight into the unsigned: `>> unsigned`
        // accepts "-2" and stores 4294967294.
        if (!io::parseNonNegativeInteger(idToken, vertex.id))
          throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node id '{}' from line '{}': expected a non-negative integer no greater than {}"), idToken, line, std::numeric_limits<unsigned int>::max()));

        auto nameStart = line.find_first_of('\"');
        auto nameEnd = line.find_last_of('\"');
        if (nameStart < nameEnd) {
          vertex.name = std::string(line.begin() + nameStart + 1, line.begin() + nameEnd);
          line = line.substr(nameEnd + 1);
          extractor.clear();
          extractor.str(line);
        } else {
          if (!(extractor >> vertex.name))
            throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node name from line '{}'"), line));
        }
        std::string rest;
        std::getline(extractor, rest);
        vertex.hasWeight = parseNodeWeight(rest.c_str(), vertex.weight, "node", vertex.id, fullLine);

        sink.onPhysicalNode(vertex);
        ++progress.numPhysicalNodes;
      }
      Console::detail(1, "{} physical nodes added", progress.numPhysicalNodes);
      return line;
    }

    template <typename Sink>
    std::string parseStateNodes(std::istream& file, const std::string&, Sink& sink)
    {
      Console::detail(1, "parsing state nodes");
      unsigned int numStateNodesFound = 0;
      std::string line;
      while (!std::getline(file, line).fail()) {
        if (io::isBlank(line) || line[0] == '#')
          continue;

        if (line[0] == '*')
          break;

        auto stateNode = parseStateNode(line);
        sink.onStateNode(stateNode);
        ++numStateNodesFound;
      }
      Console::detail(1, "{} state nodes added", numStateNodesFound);
      return line;
    }

    template <typename Sink>
    std::string parseLinks(std::istream& file, Sink& sink, ParseProgress& progress)
    {
      bool parsingLinks = false;
      std::string line;
      while (!std::getline(file, line).fail()) {
        if (io::isBlank(line) || line[0] == '#')
          continue;

        if (line[0] == '*')
          break;

        if (!parsingLinks) {
          parsingLinks = true;
          Console::detail(1, "parsing links");
        }

        sink.onLink(parseLink(line));
        ++progress.numLinks;
      }
      if (parsingLinks)
        Console::detail(1, "{} links", progress.numLinks);
      return line;
    }

    template <typename Sink>
    std::string parseMultilayerLinks(std::istream& file, Sink& sink, const NetworkInputOptions& options, ParseProgress& progress)
    {
      Console::detail(1, "parsing multilayer links");

      if (options.matchableMultilayerIds > 0) {
        Console::detail(1, "creating matchable state ids: nodeId << (log2({}) + 1) | layerId", options.matchableMultilayerIds);
      }

      std::string line;
      while (!std::getline(file, line).fail()) {
        if (io::isBlank(line) || line[0] == '#')
          continue;

        if (line[0] == '*')
          break;

        const auto link = parseMultilayerLink(line);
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
      return line;
    }

    template <typename Sink>
    std::string parseMultilayerIntraLinks(std::istream& file, Sink& sink, const NetworkInputOptions& options, ParseProgress& progress)
    {
      Console::detail(1, "parsing intra-layer links");

      if (options.matchableMultilayerIds > 0) {
        Console::detail(1, "creating matchable state ids: nodeId << (log2({}) + 1) | layerId", options.matchableMultilayerIds);
      }

      std::string line;
      while (!std::getline(file, line).fail()) {
        if (io::isBlank(line) || line[0] == '#')
          continue;

        if (line[0] == '*')
          break;

        const auto link = parseMultilayerIntraLink(line);
        sink.onMultilayerIntraLink(link);
        progress.layers.insert(link.layer);
        ++progress.numIntraLayerLinks;
      }
      Console::detail(1, "{} intra-layer links", progress.numIntraLayerLinks);
      return line;
    }

    template <typename Sink>
    std::string parseMultilayerInterLinks(std::istream& file, Sink& sink, ParseProgress& progress)
    {
      Console::detail(1, "parsing inter-layer links");
      std::string line;
      while (!std::getline(file, line).fail()) {
        if (io::isBlank(line) || line[0] == '#')
          continue;

        if (line[0] == '*')
          break;

        const auto link = parseMultilayerInterLink(line);
        sink.onMultilayerInterLink(link);
        progress.layers.insert(link.sourceLayer);
        progress.layers.insert(link.targetLayer);
        ++progress.numInterLayerLinks;
      }
      Console::detail(1, "{} inter-layer links", progress.numInterLayerLinks);
      return line;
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
      std::string line;
      while (!std::getline(file, line).fail()) {
        if (io::isBlank(line) || line[0] == '#')
          continue;

        if (line[0] == '*')
          break;

        sink.onBipartiteLink(line, parseLink(line));
      }
      return line;
    }

    inline std::string ignoreSection(std::istream& file, const std::string& heading)
    {
      Console::note(0, "Ignoring unrecognized section '{}'.", heading);
      std::string line;
      while (!std::getline(file, line).fail()) {
        if (line[0] == '*')
          break;
      }
      return line;
    }

    template <typename Sink>
    void parseNetwork(InputFile& file,
                      const InsensitiveStringSet& validHeadings,
                      const InsensitiveStringSet& ignoreHeadings,
                      Sink& sink,
                      const NetworkInputOptions& options,
                      const std::string& startHeading = "")
    {
      std::istream& input = file.stream();
      ParseProgress progress;

      std::string heading = !startHeading.empty() ? startHeading : parseLinks(input, sink, progress);

      while (!heading.empty() && heading[0] == '*') {
        std::string headingLowerCase = io::tolower(io::firstWord(heading));
        if (validHeadings.count(headingLowerCase) == 0) {
          throw std::runtime_error(fmt::format(FMT_STRING("Unrecognized heading in network file: '{}'."), headingLowerCase));
        }
        bool shouldIgnoreHeading = ignoreHeadings.count(headingLowerCase) > 0;
        if (!shouldIgnoreHeading && headingLowerCase == "*vertices") {
          heading = parseVertices(input, heading, sink, progress);
        } else if (!shouldIgnoreHeading && headingLowerCase == "*states") {
          heading = parseStateNodes(input, heading, sink);
        } else if (!shouldIgnoreHeading && headingLowerCase == "*edges") {
          if (!options.undirectedLinks) {
            Log() << "\n";
            Console::note(0, "Links marked as undirected but parsed as directed.");
          }
          heading = parseLinks(input, sink, progress);
        } else if (!shouldIgnoreHeading && headingLowerCase == "*arcs") {
          if (options.undirectedLinks) {
            Log() << "\n";
            Console::note(0, "Links marked as directed but parsed as undirected.");
          }
          heading = parseLinks(input, sink, progress);
        } else if (!shouldIgnoreHeading && headingLowerCase == "*links") {
          heading = parseLinks(input, sink, progress);
        } else if (!shouldIgnoreHeading && (headingLowerCase == "*multilayer" || headingLowerCase == "*multiplex")) {
          heading = parseMultilayerLinks(input, sink, options, progress);
        } else if (!shouldIgnoreHeading && headingLowerCase == "*intra") {
          heading = parseMultilayerIntraLinks(input, sink, options, progress);
        } else if (!shouldIgnoreHeading && headingLowerCase == "*inter") {
          heading = parseMultilayerInterLinks(input, sink, progress);
        } else if (!shouldIgnoreHeading && headingLowerCase == "*bipartite") {
          heading = parseBipartiteLinks(input, heading, sink);
        } else {
          heading = ignoreSection(input, headingLowerCase);
        }
      }

      Console::detail(1, "done");
    }

  } // namespace detail

  template <typename Sink>
  void parseNetworkInput(InputFile& file, Sink& sink, const NetworkInputOptions& options)
  {
    Console::detail(1, "parsing {} network from {}", options.undirectedLinks ? "undirected" : "directed", file.path());
    detail::parseNetwork(file, detail::generalValidHeadings(), detail::generalIgnoredHeadings(), sink, options);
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
    std::istream& input = file.stream();
    std::string line;
    unsigned int numMetaDataColumns = 0;
    unsigned int numMetaDataRows = 0;
    while (!std::getline(input, line).fail()) {
      if (io::isBlank(line) || line[0] == '#')
        continue;

      if (line[0] == '*')
        break;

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
      numMetaDataColumns = std::max<unsigned int>(numMetaDataColumns, metaData.size());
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
