/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "JsonNetworkInputParser.h"
#include "InputFile.h"
#include "JsonFields.h"
#include "JsonNetworkHeader.h"
#include "Network.h"
#include "NetworkInputParser.h"
#include "StateNetwork.h"
#include "../utils/Console.h"
#include "../utils/format.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace infomap {
namespace input {

  namespace {

    // A number in the document, and whether it is an integer, as 1.0 also is
    struct Number {
      double value = 0.0;
      bool integral = false;
    };

    constexpr unsigned int maxId = std::numeric_limits<unsigned int>::max();
    constexpr unsigned int maxCategory = std::numeric_limits<int>::max(); // The network holds them as int

    unsigned int toUnsigned(const Number& number, const char* what, const char* requirement, unsigned int min = 0, unsigned int max = maxId)
    {
      unsigned int value = 0;
      if (!number.integral || !coerceUnsigned(number.value, value) || value < min || value > max)
        throw std::runtime_error(fmt::format(FMT_STRING("Invalid {} '{}' (must be {})"), what, number.value, requirement));
      return value;
    }

    unsigned int toId(const Number& number, const char* what) { return toUnsigned(number, what, "a non-negative integer <= 4294967295"); }

    unsigned int toModule(const Number& number) { return toUnsigned(number, "path module", "a positive integer", 1); }

    // The weight of a node goes to the flow as it is, while the network checks that of a link
    double toNodeWeight(const Number& number, const char* what)
    {
      if (!(number.value >= 0) || !std::isfinite(number.value))
        throw std::runtime_error(fmt::format(FMT_STRING("Invalid {} '{}' (must be a finite non-negative number)"), what, number.value));
      return number.value;
    }

    // What has been read of an object in one of the arrays

    struct PendingNode {
      unsigned int id = 0;
      bool hasId = false;
      std::string name;
      bool hasName = false;
      double weight = 1.0;
      bool hasWeight = false;
      bool hasMeta = false;
      int meta = 0;
      std::vector<unsigned int> path;
    };

    struct PendingState {
      StateNetwork::StateNode node;
      bool hasId = false;
      bool hasPhysicalId = false;
      bool hasWeight = false;
      std::vector<unsigned int> path;
    };

    struct PendingEdge {
      LinkTriple link { 0, 0, 1.0 };
      bool hasSource = false;
      bool hasTarget = false;
      std::vector<unsigned int> layers;
    };

    // Takes the values of the document as the JSON parser comes to them, and gives each node, state
    // and edge to the network when its object ends
    class ContentSaxHandler {
    public:
      ContentSaxHandler(const JsonNetworkHeader& header, Network& network) : m_header(header), m_network(network) {}

      bool null()
      {
        checkValue(ValueType::Null);
        return true;
      }

      bool boolean(bool)
      {
        checkValue(ValueType::Boolean);
        return true;
      }

      bool number_integer(std::int64_t value)
      {
        onNumber({ static_cast<double>(value), true });
        return true;
      }

      bool number_unsigned(std::uint64_t value)
      {
        onNumber({ static_cast<double>(value), true });
        return true;
      }

      bool number_float(double value, const std::string&)
      {
        onNumber({ value, std::floor(value) == value });
        return true;
      }

      bool string(std::string& value)
      {
        checkValue(ValueType::String);
        if (isFieldValue() && isAt(ElementField::Name)) {
          if (m_section == Section::Nodes) {
            m_node.name = value;
            m_node.hasName = true;
          } else if (m_section == Section::States) {
            m_state.node.name = value;
          }
        }
        return true;
      }

      bool binary(nlohmann::json::binary_t&) { return true; }

      bool start_object(std::size_t)
      {
        checkValue(ValueType::Object);
        ++m_objectDepth;
        return true;
      }

      bool key(std::string& name)
      {
        if (atRoot()) {
          m_rootField = findRootField(name);
          if (m_rootField == nullptr)
            noteUnknownField("(root)", name);
        } else if (inElement() && m_section != Section::None) {
          refuseMisplacedField(name);
          m_elementField = findElementField(name);
          if (m_elementField == nullptr)
            noteUnknownField(elementName(), name);
        }
        return true;
      }

      bool end_object()
      {
        if (inElement()) {
          endElement();
          ++m_elementIndex;
        }
        --m_objectDepth;
        return true;
      }

      bool start_array(std::size_t)
      {
        checkValue(ValueType::Array);
        ++m_arrayDepth;
        if (m_objectDepth == 1 && m_arrayDepth == 1) {
          m_elementIndex = 0;
          m_section = sectionOf(m_rootField);
        }
        return true;
      }

      bool end_array()
      {
        if (isInFieldArray() && isAt(ElementField::Path) && ((m_section == Section::Nodes && m_node.path.empty()) || (m_section == Section::States && m_state.path.empty())))
          throw std::runtime_error(fmt::format(FMT_STRING("Invalid JSON field {}s[{}].path: expected at least one module"), elementName(), m_elementIndex));
        --m_arrayDepth;
        if (atRoot())
          m_section = Section::None;
        return true;
      }

      bool parse_error(std::size_t position, const std::string& lastToken, const nlohmann::json::exception& error) { throwJsonSyntaxError(position, lastToken, error); }

    private:
      // The array at the root that is being read
      enum class Section : std::uint8_t {
        None,
        Nodes,
        States,
        Edges
      };

      static Section sectionOf(const FieldType<RootField>* field)
      {
        if (field == nullptr)
          return Section::None;
        switch (field->field) {
        case RootField::Nodes:
          return Section::Nodes;
        case RootField::States:
          return Section::States;
        case RootField::Edges:
          return Section::Edges;
        default:
          return Section::None;
        }
      }

      // The fields of the elements in the arrays
      enum class ElementField : std::uint8_t {
        Id,
        Node,
        Name,
        Weight,
        Meta,
        Path,
        Source,
        Target,
        Layers
      };

      bool atRoot() const { return m_objectDepth == 1 && m_arrayDepth == 0; }
      bool inElement() const { return m_objectDepth == 2; }
      // The value of a field of the element, and not of an object or an array in it
      bool isFieldValue() const { return m_objectDepth == 2 && m_arrayDepth == 1; }
      bool isInFieldArray() const { return m_objectDepth == 2 && m_arrayDepth == 2; }
      bool isAt(ElementField field) const { return m_elementField != nullptr && m_elementField->field == field; }

      const char* elementName() const
      {
        switch (m_section) {
        case Section::Nodes:
          return "node";
        case Section::States:
          return "state";
        case Section::Edges:
          return "edge";
        case Section::None:
          break;
        }
        return "";
      }

      const FieldType<ElementField>* findElementField(const std::string& name) const
      {
        static const FieldType<ElementField> nodeFields[] = {
          { "id", ElementField::Id, ValueType::Number },
          { "name", ElementField::Name, ValueType::String },
          { "weight", ElementField::Weight, ValueType::Number },
          { "meta", ElementField::Meta, ValueType::Number },
          { "path", ElementField::Path, ValueType::Array },
        };
        static const FieldType<ElementField> stateFields[] = {
          { "id", ElementField::Id, ValueType::Number },
          { "node", ElementField::Node, ValueType::Number },
          { "name", ElementField::Name, ValueType::String },
          { "weight", ElementField::Weight, ValueType::Number },
          { "path", ElementField::Path, ValueType::Array },
        };
        static const FieldType<ElementField> edgeFields[] = {
          { "source", ElementField::Source, ValueType::Number },
          { "target", ElementField::Target, ValueType::Number },
          { "weight", ElementField::Weight, ValueType::Number },
          { "layers", ElementField::Layers, ValueType::Array },
        };
        switch (m_section) {
        case Section::Nodes:
          return findField(nodeFields, name);
        case Section::States:
          return findField(stateFields, name);
        case Section::Edges:
          return findField(edgeFields, name);
        case Section::None:
          break;
        }
        return nullptr;
      }

      // Called for each value before it is read. One of the wrong type is an error, as the field
      // would else keep its default: a weight of null, which is how JavaScript writes NaN, would be 1.
      void checkValue(ValueType type) const
      {
        if (m_section == Section::None)
          return;
        if (m_objectDepth == 1 && m_arrayDepth == 1) {
          if (type != ValueType::Object)
            throw std::runtime_error(fmt::format(FMT_STRING("Invalid JSON value {}s[{}]: expected an object, got {}"), elementName(), m_elementIndex, describe(type)));
          return;
        }
        if (!inElement() || m_elementField == nullptr)
          return;
        const bool isItem = m_arrayDepth == 2;
        const auto expected = isItem ? ValueType::Number : m_elementField->type;
        if (type != expected)
          throw std::runtime_error(fmt::format(FMT_STRING("Invalid JSON field {}s[{}].{}{}: expected {}, got {}"), elementName(), m_elementIndex, m_elementField->name, isItem ? "[]" : "", describe(expected), describe(type)));
      }

      // Fields that have a meaning somewhere else in the format. Ignored, they would give another
      // network, or lose what the file says about the node.
      void refuseMisplacedField(const std::string& field) const
      {
        const char* hint = nullptr;
        if (m_section == Section::Nodes && field == "label")
          hint = "the name of a node is given as 'name'";
        else if (m_section == Section::States && field == "meta")
          hint = "metadata is given on nodes[]";
        else if (m_section == Section::Edges && m_header.networkType != JsonNetworkType::Multilayer && (field == "layers" || field == "layer"))
          hint = "layers require \"type\": \"multilayer\"";
        if (hint != nullptr)
          throw std::runtime_error(fmt::format(FMT_STRING("Invalid JSON field {}s[{}].{}: {}"), elementName(), m_elementIndex, field, hint));
      }

      void noteUnknownField(const std::string& context, const std::string& field)
      {
        const std::string label = context + "." + field;
        if (m_notedFields.insert(label).second)
          Console::note(0, "Ignoring unrecognized JSON field '{}'.", label);
      }

      void onNumber(const Number& number)
      {
        checkValue(ValueType::Number);
        if (!isFieldValue() && !(isInFieldArray() && (isAt(ElementField::Path) || isAt(ElementField::Layers))))
          return;
        switch (m_section) {
        case Section::Nodes:
          onNodeNumber(number);
          break;
        case Section::States:
          onStateNumber(number);
          break;
        case Section::Edges:
          onEdgeNumber(number);
          break;
        case Section::None:
          break;
        }
      }

      void onNodeNumber(const Number& number)
      {
        if (isAt(ElementField::Id)) {
          m_node.id = toId(number, "node id");
          m_node.hasId = true;
        } else if (isAt(ElementField::Weight)) {
          m_node.weight = toNodeWeight(number, "node weight");
          m_node.hasWeight = true;
        } else if (isAt(ElementField::Meta)) {
          m_node.meta = static_cast<int>(toUnsigned(number, "node meta", "a non-negative integer no greater than 2147483647", 0, maxCategory));
          m_node.hasMeta = true;
        } else if (isAt(ElementField::Path) && isInFieldArray()) {
          m_node.path.push_back(toModule(number));
        }
      }

      void onStateNumber(const Number& number)
      {
        if (isAt(ElementField::Id)) {
          m_state.node.id = toId(number, "state id");
          m_state.hasId = true;
        } else if (isAt(ElementField::Node)) {
          m_state.node.physicalId = toUnsigned(number, "state physical node", "a non-negative integer");
          m_state.hasPhysicalId = true;
        } else if (isAt(ElementField::Weight)) {
          m_state.node.weight = toNodeWeight(number, "state weight");
          m_state.hasWeight = true;
        } else if (isAt(ElementField::Path) && isInFieldArray()) {
          m_state.path.push_back(toModule(number));
        }
      }

      void onEdgeNumber(const Number& number)
      {
        if (isAt(ElementField::Source)) {
          m_edge.link.source = toId(number, "edge source");
          m_edge.hasSource = true;
        } else if (isAt(ElementField::Target)) {
          m_edge.link.target = toId(number, "edge target");
          m_edge.hasTarget = true;
        } else if (isAt(ElementField::Weight)) {
          m_edge.link.weight = number.value;
        } else if (isAt(ElementField::Layers) && isInFieldArray()) {
          m_edge.layers.push_back(toUnsigned(number, "layer id", "a non-negative integer"));
        }
      }

      void endElement()
      {
        switch (m_section) {
        case Section::Nodes:
          addNode();
          m_node = PendingNode {};
          break;
        case Section::States:
          addState();
          m_state = PendingState {};
          break;
        case Section::Edges:
          addEdge();
          m_edge = PendingEdge {};
          break;
        case Section::None:
          break;
        }
      }

      void addNode()
      {
        if (!m_node.hasId)
          throw std::runtime_error("JSON node is missing the required 'id' field");
        if (m_header.networkType == JsonNetworkType::Multilayer && !m_node.path.empty())
          throw std::runtime_error("'path' on a node is invalid for a multilayer network; use type 'state' with states[].path");
        if (m_node.hasWeight)
          m_network.addPhysicalNode(m_node.id, m_node.weight);
        else
          m_network.addPhysicalNode(m_node.id);
        // A node without a name is written with its id. An empty name would replace it.
        if (m_node.hasName)
          m_network.addPhysicalNode(m_node.id, m_node.name);
        if (m_node.hasMeta)
          m_network.addMetaData(m_node.id, m_node.meta);
        if (!m_node.path.empty())
          m_network.addInitialPartitionPath(m_node.id, m_node.path, TreeLeafIdType::physical);
      }

      void addState()
      {
        if (!m_state.hasId || !m_state.hasPhysicalId)
          throw std::runtime_error("JSON state is missing the required 'id'/'node' field");
        addStateNode(m_network, m_state.node, m_state.hasWeight);
        if (!m_state.path.empty())
          m_network.addInitialPartitionPath(m_state.node.id, m_state.path, TreeLeafIdType::state);
      }

      void addEdge()
      {
        const auto& link = m_edge.link;
        const bool isMultilayer = m_header.networkType == JsonNetworkType::Multilayer;
        if (!m_edge.hasSource || !m_edge.hasTarget)
          throw std::runtime_error(isMultilayer ? "JSON multilayer edge is missing the required 'source'/'target' field" : "JSON edge is missing the required 'source'/'target' field");

        switch (m_header.networkType) {
        case JsonNetworkType::Multilayer:
          addMultilayerEdge();
          break;
        case JsonNetworkType::Bipartite:
          addBipartiteLink(m_network, link, fmt::format(FMT_STRING("{} {} {:g}"), link.source, link.target, link.weight));
          break;
        case JsonNetworkType::State:
          addImplicitState(link.source);
          addImplicitState(link.target);
          m_network.addLink(link.source, link.target, link.weight);
          break;
        case JsonNetworkType::Standard:
          m_network.addLink(link.source, link.target, link.weight);
          break;
        }
      }

      void addMultilayerEdge()
      {
        const auto& link = m_edge.link;
        const auto& layers = m_edge.layers;
        if (layers.empty())
          throw std::runtime_error("JSON multilayer edge is missing the required 'layers' field");

        switch (m_header.multilayerMode) {
        case JsonMultilayerMode::Full:
          if (layers.size() != 2)
            throw std::runtime_error("multilayer 'full' edge requires exactly two layer ids");
          addMultilayerLink(m_network, { layers[0], link.source }, { layers[1], link.target }, link.weight);
          break;
        case JsonMultilayerMode::Intra:
          if (layers.size() != 1)
            throw std::runtime_error("multilayer 'intra' edge requires exactly one layer id");
          m_network.addMultilayerIntraLink(layers[0], link.source, link.target, link.weight);
          break;
        case JsonMultilayerMode::IntraInter:
          if (layers.size() > 2)
            throw std::runtime_error("multilayer 'intra-inter' edge requires one or two layer ids");
          if (layers.size() == 1) {
            m_network.addMultilayerIntraLink(layers[0], link.source, link.target, link.weight);
            break;
          }
          if (link.source != link.target)
            throw std::runtime_error("multilayer 'intra-inter' inter-layer edge requires source == target (use multilayer 'full' for non-diagonal inter-layer links)");
          m_network.addMultilayerInterLink({ layers[0], link.source }, layers[1], link.weight);
          break;
        }
      }

      // Without states in the document, each id on an edge is a state of the physical node with that id
      void addImplicitState(unsigned int id)
      {
        if (m_header.hasStates || !m_implicitStates.insert(id).second)
          return;
        addStateNode(m_network, StateNetwork::StateNode(id), false);
      }

      const JsonNetworkHeader& m_header;
      Network& m_network;

      std::size_t m_objectDepth = 0;
      std::size_t m_arrayDepth = 0;
      const FieldType<RootField>* m_rootField = nullptr; // Of the last key at the root
      Section m_section = Section::None;

      std::size_t m_elementIndex = 0; // In the array of the section
      // Of the last key of the element, and not of an object in it. Null if the format does not know it.
      const FieldType<ElementField>* m_elementField = nullptr;
      PendingNode m_node;
      PendingState m_state;
      PendingEdge m_edge;

      std::set<unsigned int> m_implicitStates;
      std::set<std::string> m_notedFields;
    };

    void parseDocument(InputFile& file, Network& network)
    {
      auto header = readJsonNetworkHeader(file.stream());
      header.validate(network.config().isUndirectedClustering());
      Console::detail(1, "infomap-network type '{}'", header.type);

      // Before the links, wherever it is in the document
      if (header.networkType == JsonNetworkType::Bipartite)
        network.setBipartiteStartId(header.bipartiteStartId);

      file.rewind();
      ContentSaxHandler handler(header, network);
      nlohmann::json::sax_parse(file.stream(), &handler);
    }

  } // namespace

  bool looksLikeJsonNetwork(InputFile& file)
  {
    return file.firstNonBlank() == '{';
  }

  void parseJsonNetworkInput(InputFile& file, Network& network)
  {
    Console::detail(1, "parsing infomap-network from {}", file.path());
    file.allowRewind();

    try {
      parseDocument(file, network);
    } catch (const std::exception&) {
      // A syntax error can look like another fault, as the header is read without the contents of the
      // arrays, and mismatched brackets can hide the edges. If there is one, report that instead.
      file.rewind();
      checkJsonSyntax(file.stream());
      throw;
    }

    Console::detail(1, "done");
  }

} // namespace input
} // namespace infomap
