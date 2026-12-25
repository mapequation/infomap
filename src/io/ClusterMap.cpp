/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ClusterMap.h"
#include "InfomapError.h"
#include "../utils/Log.h"
#include "../utils/Console.h"
#include "../utils/FileURI.h"
#include "../utils/format.h"
#include <algorithm>
#include <limits>
#include <unordered_set>
#include <sstream>
#include "../utils/convert.h"

namespace infomap {

namespace {

  // A tree path is positive integers separated by ':' (1-based, kept as written).
  // Reading it with `>> unsigned` stopped at the first non-digit, so `x` and `:1` gave
  // an empty path that initTree then indexed, and `1:x` or `1.2` were cut or misread
  // without a word (#1208).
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
        if (c < '0' || c > '9')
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

  // The next blank-separated column, false at the end of the line or at a comment.
  bool nextColumn(std::istringstream& line, std::string& column)
  {
    if (!(line >> column))
      return false;
    const auto commentStart = column.find('#');
    if (commentStart != std::string::npos) {
      column.erase(commentStart);
      line.setstate(std::ios::eofbit | std::ios::failbit); // nothing after it is a column
    }
    return !column.empty();
  }

  // Reads the next column as an id and says whether there is one. A column that is
  // not a non-negative integer is an error: `>> unsigned` read "2.5" as 2 and "-1"
  // as 4294967295, and left the id out if it was text.
  bool readOptionalId(std::istringstream& columns, unsigned int& id, const char* name, const std::string& line)
  {
    std::string column;
    if (!nextColumn(columns, column))
      return false;
    if (!io::parseNonNegativeInteger(column, id))
      throw std::runtime_error(fmt::format(FMT_STRING("Can't parse {} '{}' from line '{}': expected a non-negative integer no greater than {}"), name, column, line, std::numeric_limits<unsigned int>::max()));
    return true;
  }

  double parseFlow(const std::string& column, const std::string& line)
  {
    double flow = 0.0;
    if (!io::stringToValue(column, flow))
      throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse node flow from line '{}': '{}' is not a number. Numbers are written with a decimal point, such as 0.5 or 2.5e-3."), line, column));
    return flow;
  }

} // namespace

void ClusterMap::readClusterData(const std::string& filename, bool includeFlow, const std::map<unsigned int, std::map<unsigned int, unsigned int>>* layerNodeToStateId)
{
  m_partition.clear();
  m_flowData.clear();
  m_treePaths.clear();
  m_extension.clear();
  m_filename = filename;
  m_identity = InputIdentity();
  m_isHigherOrder = false;
  m_hasTreeLeafIdType = false;
  m_treeLeafIdType = TreeLeafIdType::physical;

  // The readers throw a plain runtime_error on a missing or malformed file, and
  // FileURI an invalid_argument on a malformed name. Both are input errors (exit
  // 2), as for the network and the meta data, not internal ones (#1263). Other
  // logic errors pass through: they are bugs.
  try {
    m_extension = FileURI(filename).getExtension();
    if (m_extension == "tree" || m_extension == "ftree") {
      InputFile file(filename);
      readTree(file, includeFlow, layerNodeToStateId);
      m_identity = file.identity();
    } else if (m_extension == "clu") {
      InputFile file(filename);
      readClu(file, includeFlow, layerNodeToStateId);
      m_identity = file.identity();
    } else {
      throw std::runtime_error(fmt::format(FMT_STRING("Input cluster data from file '{}' is of unknown extension '{}'. Must be 'clu', 'tree' or 'ftree'."), filename, m_extension));
    }
  } catch (const InfomapError&) {
    throw;
  } catch (const std::runtime_error& e) {
    throw InfomapError(ExitCode::InputError, e.what());
  } catch (const std::invalid_argument& e) {
    throw InfomapError(ExitCode::InputError, e.what());
  }
}

/**
 * Sample from .tree file (physical level)
# Codelength = 3.46227314 bits.
# path flow name node_id
1:1:1 0.0384615 "1" 1
1:1:2 0.025641 "2" 2
 *
 * Sample from .tree file (state level)
# path flow name state_id node_id
1:1 0.166667 "i" 1 1
2:1 0.166667 "i" 4 1
 */
void ClusterMap::readTree(InputFile& file, bool includeFlow, const std::map<unsigned int, std::map<unsigned int, unsigned int>>* layerNodeToStateId)
{
  bool isMultilayer = layerNodeToStateId != nullptr;

  std::istream& input = file.stream();
  std::string line;
  std::istringstream lineStream;

  unsigned int lineNr = 0;
  std::unordered_set<unsigned int> seenStateIds;

  while (!std::getline(input, line).fail()) {
    ++lineNr;
    if (io::isBlank(line))
      continue;
    if (line[0] == '#') {
      // Header lines like `# path flow name node_id [...]` are just
      // human-readable decoration — the row column count is authoritative.
      continue;
    }
    if (line[0] == '*') {
      break;
    }

    lineStream.clear();
    lineStream.str(line);

    std::string pathString;
    std::string name;
    unsigned int parsedId = 0;
    unsigned int nodeId = 0;
    unsigned int layerId = 0;
    if (!(lineStream >> pathString))
      throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse tree path from line '{}'"), line));
    Path path;
    if (!parseTreePath(pathString, path))
      throw std::runtime_error(fmt::format(FMT_STRING("Invalid tree path '{}' on line {} ('{}'). A path is positive integers separated by ':', such as 1:2:1."), pathString, lineNr, line));
    // Everything between the first and the last quote, the same rule the network parser
    // uses for Pajek vertex names. Reading up to the first quote with getline truncated
    // a name that contains one and shifted the rest of the line, so Infomap could not
    // read back its own .tree: "gene "X", alias" failed as "Couldn't parse node id"
    // (#908). The written format is unchanged.
    const auto pathEnd = lineStream.tellg();
    const auto flowStart = pathEnd < 0 ? line.size() : static_cast<std::size_t>(pathEnd);
    const auto nameStart = line.find_first_of('"', flowStart);
    const auto nameEnd = line.find_last_of('"');
    const auto flow = parseFlow(io::firstWord(line.substr(flowStart, nameStart - flowStart)), line);
    if (nameStart == std::string::npos || nameEnd <= nameStart)
      throw std::runtime_error(fmt::format(FMT_STRING("Can't parse node name from line {} ('{}')."), lineNr, line));
    name = line.substr(nameStart + 1, nameEnd - nameStart - 1);
    lineStream.seekg(static_cast<std::streamoff>(nameEnd + 1));
    if (!readOptionalId(lineStream, parsedId, "node id", line))
      throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse node id from line '{}'"), line));

    const auto hasExplicitNodeId = readOptionalId(lineStream, nodeId, "node id", line);
    const auto inferredLeafIdType = hasExplicitNodeId ? TreeLeafIdType::state : TreeLeafIdType::physical;

    if (!m_hasTreeLeafIdType) {
      m_treeLeafIdType = inferredLeafIdType;
      m_hasTreeLeafIdType = true;
    } else if (inferredLeafIdType != m_treeLeafIdType) {
      // Earlier rows had a different column count. A file that mixes
      // physical-id (4 columns) and state-id (5+ columns) rows cannot be
      // parsed safely.
      throw std::runtime_error(fmt::format(FMT_STRING("Mixed state and physical tree ids are not supported in line '{}'."), line));
    }

    if (m_treeLeafIdType == TreeLeafIdType::state) {
      if (hasExplicitNodeId) {
        m_isHigherOrder = true;
      } else if (m_isHigherOrder) {
        throw std::runtime_error(fmt::format(FMT_STRING("Missing node id from line '{}'."), line));
      }
      if (isMultilayer) {
        if (!hasExplicitNodeId)
          throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse node key from line '{}'"), line));
        if (!readOptionalId(lineStream, layerId, "layer id", line))
          throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse layer id from line '{}'"), line));
      }
    }

    bool multilayerNodeFound = false;
    unsigned int stateId = parsedId;

    if (isMultilayer && m_treeLeafIdType == TreeLeafIdType::state) {
      // Re-map state id from layer/node ids in case the multilayer state ids differ
      auto it = layerNodeToStateId->find(layerId);
      if (it != layerNodeToStateId->end()) {
        auto nodeIdToStateId = it->second.find(nodeId);
        if (nodeIdToStateId != it->second.end()) {
          stateId = nodeIdToStateId->second;
          multilayerNodeFound = true;
        }
      }
      if (!multilayerNodeFound) {
        // Skip rows whose layer/node combination is not present in the network
        continue;
      }
    }

    // A states tree has one row per state node. A repeated state id put the same
    // leaf into two modules, and a multi-level tree then crashed in initTree (#1335).
    // Physical rows repeat by design on higher-order networks, one per module of a
    // split physical node, and are paired with states in normalizeTreePaths.
    if (m_treeLeafIdType == TreeLeafIdType::state && !seenStateIds.insert(stateId).second) {
      const auto node = isMultilayer ? fmt::format(FMT_STRING("Node {} in layer {}"), nodeId, layerId) : fmt::format(FMT_STRING("State id {}"), stateId);
      throw std::runtime_error(fmt::format(FMT_STRING("{} appears more than once in the tree, again on line {} ('{}'). "
                                                      "A tree with state ids has one row per state node."),
                                           node,
                                           lineNr,
                                           line));
    }

    m_treePaths.push_back({ stateId, path, m_treeLeafIdType });

    if (includeFlow)
      m_flowData[stateId] = flow;
  }
}

void ClusterMap::readClu(InputFile& file, bool includeFlow, const std::map<unsigned int, std::map<unsigned int, unsigned int>>* layerNodeToStateId)
{
  auto isMultilayer = layerNodeToStateId != nullptr;

  Console::detail(1, "reading initial partition from '{}'", file.path());
  std::istream& input = file.stream();
  std::string line;
  std::istringstream lineStream;

  while (!std::getline(input, line).fail()) {
    if (io::isBlank(line) || line[0] == '#' || line[0] == '*')
      continue;

    lineStream.clear();
    lineStream.str(line);
    // # state_id module flow node_id layer_id

    unsigned int stateId = 0;
    unsigned int nodeId = 0;
    unsigned int moduleId = 0;
    unsigned int layerId = 0;

    // Validated rather than read straight into the unsigneds: `>> unsigned`
    // accepts a leading '-' and stores the value modulo 2^32.
    std::string stateIdToken;
    std::string moduleIdToken;
    if (!(lineStream >> stateIdToken >> moduleIdToken))
      throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse node key and cluster id from line '{}'"), line));
    if (!io::parseNonNegativeInteger(stateIdToken, stateId) || !io::parseNonNegativeInteger(moduleIdToken, moduleId))
      throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse node key and cluster id from line '{}': expected two non-negative integers, got '{}' and '{}'"), line, stateIdToken, moduleIdToken));

    std::string flowColumn;
    if (nextColumn(lineStream, flowColumn)) {
      const auto flow = parseFlow(flowColumn, line);
      if (includeFlow)
        m_flowData[stateId] = flow;
    }

    auto multilayerNodeFound = false;
    if (isMultilayer) {
      if (!readOptionalId(lineStream, nodeId, "node id", line))
        throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse node key from line '{}'"), line));

      if (!readOptionalId(lineStream, layerId, "layer id", line))
        throw std::runtime_error(fmt::format(FMT_STRING("Couldn't parse layer id from line '{}'"), line));

      // get new state id from map
      auto it = layerNodeToStateId->find(layerId);

      if (it != layerNodeToStateId->end()) {
        auto nodeIdToStateId = it->second.find(nodeId);
        if (nodeIdToStateId != it->second.end()) {
          stateId = nodeIdToStateId->second;
          multilayerNodeFound = true;
        }
      }
    }

    if (isMultilayer && !multilayerNodeFound) {
      continue;
    }

    // Appended as read: a repeated id is resolved, and reported, where the rows
    // meet the network (InfomapBase::resolvePartition), the same way for a file
    // as for a partition set in memory.
    m_partition.nodeIds.push_back(stateId);
    m_partition.moduleIds.push_back(moduleId);
  }
}

} // namespace infomap
