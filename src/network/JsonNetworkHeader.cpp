/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "JsonNetworkHeader.h"
#include "JsonRootReader.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/format.h"

#include <cstddef>
#include <iterator>
#include <algorithm>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace infomap {
namespace input {

  namespace {

    template <typename T>
    struct Named {
      const char* name;
      T value;
    };

    constexpr Named<JsonNetworkType> networkTypes[] = {
      { "standard", JsonNetworkType::Standard },
      { "bipartite", JsonNetworkType::Bipartite },
      { "multilayer", JsonNetworkType::Multilayer },
      { "state", JsonNetworkType::State },
    };

    constexpr Named<JsonMultilayerMode> multilayerModes[] = {
      { "full", JsonMultilayerMode::Full },
      { "intra", JsonMultilayerMode::Intra },
      { "intra-inter", JsonMultilayerMode::IntraInter },
    };

    template <typename T, std::size_t N>
    bool findNamed(const Named<T> (&values)[N], const std::string& name, T& value)
    {
      const auto* named = std::find_if(std::begin(values), std::end(values), [&name](const Named<T>& v) { return name == v.name; });
      if (named == std::end(values))
        return false;
      value = named->value;
      return true;
    }

    // Takes the fields of the root as the JSON parser comes to them
    class HeaderSaxHandler {
    public:
      explicit HeaderSaxHandler(JsonNetworkHeader& header) : m_header(header) {}

      bool null()
      {
        checkRootValue(ValueType::Null);
        return true;
      }
      bool boolean(bool val)
      {
        checkRootValue(ValueType::Boolean);
        if (isAt(RootField::Directed)) {
          m_header.hasDirected = true;
          m_header.directed = val;
        }
        return true;
      }
      bool number_integer(std::int64_t val)
      {
        rootNumber(val);
        return true;
      }
      bool number_unsigned(std::uint64_t val)
      {
        rootNumber(val);
        return true;
      }
      bool number_float(double val, const std::string&)
      {
        rootNumber(val);
        return true;
      }
      bool string(std::string& val)
      {
        checkRootValue(ValueType::String);
        if (isAt(RootField::Format))
          m_header.format = val;
        else if (isAt(RootField::Version))
          m_header.version = val;
        else if (isAt(RootField::Type))
          m_header.type = val;
        else if (isAt(RootField::Multilayer))
          m_header.multilayer = val;
        return true;
      }
      bool binary(nlohmann::json::binary_t&) { return true; }
      bool start_object(std::size_t)
      {
        checkRootValue(ValueType::Object);
        ++m_objectDepth;
        return true;
      }
      bool key(std::string& val)
      {
        if (!atRoot())
          return true;
        m_rootField = findRootField(val);
        if (val == "layers")
          fail("Invalid JSON field 'layers': layers are given on each edge, as edges[].layers");
        return true;
      }
      bool end_object()
      {
        --m_objectDepth;
        return true;
      }
      bool start_array(std::size_t)
      {
        checkRootValue(ValueType::Array);
        if (isAt(RootField::Edges))
          m_header.hasEdges = true;
        else if (isAt(RootField::States))
          m_header.hasStates = true;
        ++m_arrayDepth;
        return true;
      }
      bool end_array()
      {
        --m_arrayDepth;
        return true;
      }
      bool parse_error(std::size_t position, const std::string& lastToken, const nlohmann::json::exception& error) { throwJsonSyntaxError(position, lastToken, error); }

    private:
      bool atRoot() const { return m_objectDepth == 1 && m_arrayDepth == 0; }
      bool isAt(RootField field) const { return atRoot() && m_rootField != nullptr && m_rootField->field == field; }

      void fail(std::string message)
      {
        if (m_header.error.empty())
          m_header.error = std::move(message);
      }

      void checkRootValue(ValueType type)
      {
        if (atRoot() && m_rootField != nullptr && m_rootField->type != type)
          fail(fmt::format(FMT_STRING("Invalid JSON field '{}': expected {}, got {}"), m_rootField->name, describe(m_rootField->type), describe(type)));
      }

      template <typename T>
      void rootNumber(T val)
      {
        checkRootValue(ValueType::Number);
        if (!isAt(RootField::BipartiteStartId))
          return;
        if (!coerceUnsigned(val, m_header.bipartiteStartId))
          fail(fmt::format(FMT_STRING("Invalid bipartiteStartId '{}' (must be a non-negative integer <= {})"), val, std::numeric_limits<unsigned int>::max()));
        m_header.hasBipartiteStartId = true;
      }

      JsonNetworkHeader& m_header;
      std::size_t m_objectDepth = 0;
      std::size_t m_arrayDepth = 0;
      const FieldType<RootField>* m_rootField = nullptr; // Of the last key at the root. Null if the format does not know it
    };

  } // namespace

  const FieldType<RootField>* findRootField(const std::string& name)
  {
    static const FieldType<RootField> fields[] = {
      { "format", RootField::Format, ValueType::String },
      { "version", RootField::Version, ValueType::String },
      { "type", RootField::Type, ValueType::String },
      { "directed", RootField::Directed, ValueType::Boolean },
      { "multilayer", RootField::Multilayer, ValueType::String },
      { "bipartiteStartId", RootField::BipartiteStartId, ValueType::Number },
      { "nodes", RootField::Nodes, ValueType::Array },
      { "states", RootField::States, ValueType::Array },
      { "edges", RootField::Edges, ValueType::Array },
    };
    return findField(fields, name);
  }

  void JsonNetworkHeader::validate(const NetworkInputOptions& options)
  {
    if (format != "infomap-network")
      throw std::runtime_error(fmt::format(FMT_STRING("Not an infomap-network document (format = '{}')"), format));
    if (version != "1.0")
      throw std::runtime_error(fmt::format(FMT_STRING("Unsupported infomap-network version '{}' (this build supports 1.0)"), version));

    if (!error.empty())
      throw std::runtime_error(error);
    if (!hasEdges)
      throw std::runtime_error("infomap-network is missing the required 'edges' field");

    if (!findNamed(networkTypes, type, networkType))
      throw std::runtime_error(fmt::format(FMT_STRING("Unknown infomap-network type '{}'"), type));

    // 'directed' is advisory (like *Edges/*Arcs in the text format): the run
    // flag governs the flow model. Multilayer flow handles direction itself.
    if (hasDirected && networkType != JsonNetworkType::Multilayer) {
      const bool runDirected = !options.undirectedLinks;
      if (directed != runDirected) {
        Log::write(0, "\n");
        Console::note(0, "JSON 'directed': {} but links parsed as {}.", directed ? "true" : "false", runDirected ? "directed" : "undirected");
      }
    }

    if (networkType == JsonNetworkType::Bipartite && !hasBipartiteStartId)
      throw std::runtime_error("infomap-network type 'bipartite' requires a numeric 'bipartiteStartId'");

    if (networkType != JsonNetworkType::Bipartite && hasBipartiteStartId)
      Console::note(0, "Ignoring JSON 'bipartiteStartId': the network type is '{}', not 'bipartite'.", type);

    if (!findNamed(multilayerModes, multilayer, multilayerMode))
      throw std::runtime_error(fmt::format(FMT_STRING("Unknown multilayer mode '{}'"), multilayer));
  }

  JsonNetworkHeader readJsonNetworkHeader(std::istream& stream)
  {
    JsonNetworkHeader header;
    HeaderSaxHandler handler(header);
    RootLevelReader reader(stream);
    nlohmann::json::sax_parse(RootLevelIterator(reader), RootLevelIterator(), &handler);
    return header;
  }

  void checkJsonSyntax(std::istream& stream)
  {
    JsonNetworkHeader header;
    HeaderSaxHandler handler(header);
    nlohmann::json::sax_parse(stream, &handler);
  }

} // namespace input
} // namespace infomap
