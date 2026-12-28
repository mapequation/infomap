/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ClusterMap.h"
#include "../utils/InfomapError.h"
#include "InputNumbers.h"
#include "InputRows.h"
#include "../utils/Log.h"
#include "../utils/Console.h"
#include "../utils/FileURI.h"
#include "../utils/format.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>
#include <utility>
#include "../utils/convert.h"

namespace infomap {

namespace {

  // A tree path is positive integers separated by ':' (1-based, kept as written).
  // Reading it with `>> unsigned` would stop at the first non-digit, and so cut or misread
  // `x`, `:1`, `1:x` and `1.2` without a word.
  bool parseTreePath(const std::string& pathString, Path& path)
  {
    std::size_t start = 0;
    while (true) {
      const auto end = std::min(pathString.find(':', start), pathString.size());
      if (end == start)
        return false;
      unsigned long long childNumber = 0;
      for (auto i = start; i < end; ++i) {
        const char c = pathString[i];
        if (!text::isDigit(c))
          return false;
        childNumber = childNumber * 10 + static_cast<unsigned int>(c - '0');
        if (childNumber > std::numeric_limits<unsigned int>::max())
          return false;
      }
      if (childNumber == 0)
        return false;
      path.push_back(static_cast<unsigned int>(childNumber));
      if (end == pathString.size())
        return true;
      start = end + 1;
    }
  }

  // Reads the column at or after `position`, and moves `position` past it. False at the end of the
  // line or at a comment.
  bool readColumn(const std::string& line, std::size_t& position, std::string& column)
  {
    if (!text::readWord(line, position, column))
      return false;
    const auto commentStart = column.find('#');
    if (commentStart != std::string::npos) {
      column.erase(commentStart);
      position = line.size(); // nothing after it is a column
    }
    return !column.empty();
  }

  // Reads the next column as an id and says whether there is one. A column that is
  // not a non-negative integer is an error: `>> unsigned` read "2.5" as 2 and "-1"
  // as 4294967295, and left the id out if it was text.
  bool readOptionalId(const std::string& line, std::size_t& position, unsigned int& id, const char* name)
  {
    std::string column;
    if (!readColumn(line, position, column))
      return false;
    if (!text::parseNonNegativeInteger(column, id))
      throw std::runtime_error(fmt::format(FMT_STRING("Can't parse {} '{}' from line '{}': expected a non-negative integer no greater than {}"), name, column, line, std::numeric_limits<unsigned int>::max()));
    return true;
  }

  // Looks up the state node of a physical node in a layer, and says whether the network
  // has it. The state ids of a multilayer file can differ from those of the network.
  bool findStateId(const ClusterMap::LayerNodeToStateId& layerNodeToStateId, unsigned int layerId, unsigned int nodeId, unsigned int& stateId)
  {
    const auto layer = layerNodeToStateId.find(layerId);
    if (layer == layerNodeToStateId.end())
      return false;
    const auto node = layer->second.find(nodeId);
    if (node == layer->second.end())
      return false;
    stateId = node->second;
    return true;
  }

  void checkFlow(const std::string& column, const std::string& line)
  {
    // The parser's own error for a hexadecimal number does not show the line
    const bool isHexadecimal = column.find_first_of("xX") != std::string::npos;
    const char* end = column.c_str();
    double flow = 0.0;
    if (isHexadecimal || !input::parseOptionalDouble(end, flow) || end != column.c_str() + column.size() || !std::isfinite(flow))
      throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse node flow from line '{}': '{}' is not a number. Numbers are written with a decimal point, such as 0.5 or 2.5e-3."), line, column));
  }

  ClusterMap::Format formatOf(const std::string& filename)
  {
    const std::string extension = FileURI(filename).getExtension();
    if (extension == "clu")
      return ClusterMap::Format::Clu;
    if (extension == "tree" || extension == "ftree")
      return ClusterMap::Format::Tree;
    throw std::runtime_error(fmt::format(FMT_STRING("Input cluster data from file '{}' is of unknown extension '{}'. Must be 'clu', 'tree' or 'ftree'."), filename, extension));
  }

} // namespace

void ClusterMap::readClusterData(const std::string& filename, const LayerNodeToStateId* layerNodeToStateId)
{
  m_partition.clear();
  m_treePaths.clear();
  m_format = Format::None;
  m_filename = filename;
  m_identity = InputIdentity();

  // The readers throw a plain runtime_error on a missing or malformed file, and
  // FileURI an invalid_argument on a malformed name. Both are input errors (exit
  // 2), as for the network and the meta data, not internal ones. Other
  // logic errors pass through: they are bugs.
  try {
    m_format = formatOf(filename);
    InputFile file(filename);
    if (m_format == Format::Tree)
      readTree(file, layerNodeToStateId);
    else
      readClu(file, layerNodeToStateId);
    m_identity = file.identity();
  } catch (const InfomapError&) {
    throw;
  } catch (const std::runtime_error& e) {
    throw InfomapError(ExitCode::InputError, e.what());
  } catch (const std::invalid_argument& e) {
    throw InfomapError(ExitCode::InputError, e.what());
  }
}

namespace {

  // One row of a .tree file. It has an id of a physical node, or of a state node and of its
  // physical node, and on a multilayer network also of its layer:
  //   1:1:1 0.0384615 "1" 1
  //   1:1 0.166667 "i" 1 1
  struct TreeRow {
    Path path;
    unsigned int id = 0;
    unsigned int nodeId = 0; // Of a state node
    unsigned int layerId = 0; // Of a state node in a multilayer network
    TreeLeafIdType idType = TreeLeafIdType::physical;
  };

  TreeRow parseTreeRow(const std::string& line, unsigned int lineNr, bool isMultilayer)
  {
    TreeRow row;
    std::size_t position = 0;
    std::string path;
    if (!text::readWord(line, position, path))
      throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse tree path from line '{}'"), line));
    if (!parseTreePath(path, row.path))
      throw std::runtime_error(fmt::format(FMT_STRING("Invalid tree path '{}' on line {} ('{}'). A path is positive integers separated by ':', such as 1:2:1."), path, lineNr, line));

    // The name is everything between the first and the last quote, as for the vertices of a
    // Pajek file. It can contain quotes itself, as in "gene "X", alias".
    const auto nameStart = line.find('"', position);
    const auto nameEnd = line.rfind('"');
    checkFlow(text::firstWord(line.substr(position, nameStart - position)), line);
    if (nameStart == std::string::npos || nameEnd <= nameStart)
      throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node name from line {} ('{}')."), lineNr, line));

    position = nameEnd + 1;
    if (!readOptionalId(line, position, row.id, "node id"))
      throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse node id from line '{}'"), line));
    if (readOptionalId(line, position, row.nodeId, "node id")) {
      row.idType = TreeLeafIdType::state;
      if (isMultilayer && !readOptionalId(line, position, row.layerId, "layer id"))
        throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse layer id from line '{}'"), line));
    }
    return row;
  }

} // namespace

void ClusterMap::readTree(InputFile& file, const LayerNodeToStateId* layerNodeToStateId)
{
  const bool isMultilayer = layerNodeToStateId != nullptr;
  std::unordered_set<unsigned int> seenStateIds;
  auto idType = TreeLeafIdType::physical; // The same in every row
  bool haveRow = false;

  // A comment such as `# path flow name node_id [...]` is there for people. The columns
  // of the rows say what they hold.
  input::RowReader rows(file.stream());
  while (rows.next()) {
    const std::string& line = rows.line();
    TreeRow row = parseTreeRow(line, rows.lineNumber(), isMultilayer);
    if (haveRow && row.idType != idType)
      throw std::runtime_error(fmt::format(FMT_STRING("Mixed state and physical tree ids are not supported in line '{}'."), line));
    idType = row.idType;
    haveRow = true;

    if (row.idType == TreeLeafIdType::state) {
      if (isMultilayer && !findStateId(*layerNodeToStateId, row.layerId, row.nodeId, row.id))
        continue; // The network has no such node

      // A repeated state id would put the same leaf into two modules. Physical ids repeat by
      // design on higher-order networks, one for each module that the physical node is in, and
      // are paired with states in normalizeTreePaths.
      if (!seenStateIds.insert(row.id).second) {
        const auto node = isMultilayer ? fmt::format(FMT_STRING("Node {} in layer {}"), row.nodeId, row.layerId) : fmt::format(FMT_STRING("State id {}"), row.id);
        throw std::runtime_error(fmt::format(FMT_STRING("{} appears more than once in the tree, again on line {} ('{}'). "
                                                        "A tree with state ids has one row per state node."),
                                             node,
                                             rows.lineNumber(),
                                             line));
      }
    }
    m_treePaths.push_back({ row.id, std::move(row.path), row.idType });
  }
}

void ClusterMap::readClu(InputFile& file, const LayerNodeToStateId* layerNodeToStateId)
{
  auto isMultilayer = layerNodeToStateId != nullptr;

  Console::detail(1, "reading initial partition from '{}'", file.path());
  input::RowReader rows(file.stream(), input::RowReader::Headings::skip);
  while (rows.next()) {
    const std::string& line = rows.line();
    // # state_id module flow node_id layer_id

    unsigned int stateId = 0;
    unsigned int nodeId = 0;
    unsigned int moduleId = 0;
    unsigned int layerId = 0;

    // Validated rather than read straight into the unsigneds: `>> unsigned`
    // accepts a leading '-' and stores the value modulo 2^32.
    std::string stateIdToken;
    std::string moduleIdToken;
    std::size_t position = 0;
    if (!text::readWord(line, position, stateIdToken) || !text::readWord(line, position, moduleIdToken))
      throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse node key and cluster id from line '{}'"), line));
    if (!text::parseNonNegativeInteger(stateIdToken, stateId) || !text::parseNonNegativeInteger(moduleIdToken, moduleId))
      throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse node key and cluster id from line '{}': expected two non-negative integers, got '{}' and '{}'"), line, stateIdToken, moduleIdToken));

    std::string flowColumn;
    if (readColumn(line, position, flowColumn))
      checkFlow(flowColumn, line);

    if (isMultilayer) {
      if (!readOptionalId(line, position, nodeId, "node id"))
        throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse node key from line '{}'"), line));

      if (!readOptionalId(line, position, layerId, "layer id"))
        throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse layer id from line '{}'"), line));

      if (!findStateId(*layerNodeToStateId, layerId, nodeId, stateId))
        continue; // the network has no such node
    }

    // Appended as read: a repeated id is resolved, and reported, where the rows
    // meet the network (resolvePartition), the same way for a file
    // as for a partition set in memory.
    m_partition.nodeIds.push_back(stateId);
    m_partition.moduleIds.push_back(moduleId);
  }
}

} // namespace infomap
