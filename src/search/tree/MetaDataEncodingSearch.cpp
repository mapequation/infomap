/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#if INFOMAP_FEATURE_METADATA_ENCODING

#include "MetaDataEncodingSearch.h"
#include "TwoLevelSearch.h"
#include "../PartitionSearch.h"
#include "../../flow/MetaDataEncodingFlow.h"
#include "../../network/Network.h"
#include "../../objective/MetaDataEncodingMapEquation.h"
#include "../../utils/Console.h"
#include "../../utils/Log.h"
#include "../../utils/convert.h"
#include "../../utils/format.h"

#include <algorithm>
#include <map>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  // A search that continues from a class move or returns to a kept partition runs a part of
  // the tune loop only. Give the limit back on the way out, also when the run is interrupted.
  class ScopedTuneIterationLimit {
  public:
    ScopedTuneIterationLimit(Config& config, unsigned int limit)
        : m_config(config), m_previous(config.tuneIterationLimit)
    {
      m_config.tuneIterationLimit = limit;
    }

    ~ScopedTuneIterationLimit()
    {
      m_config.tuneIterationLimit = m_previous;
    }

    ScopedTuneIterationLimit(const ScopedTuneIterationLimit&) = delete;
    ScopedTuneIterationLimit& operator=(const ScopedTuneIterationLimit&) = delete;

  private:
    Config& m_config;
    unsigned int m_previous;
  };

  // The parent of each leaf node, numbered in the order of the leaf nodes
  std::vector<unsigned int> parentOfLeafNodes(const PartitionTree& tree)
  {
    std::vector<unsigned int> modules;
    modules.reserve(tree.numLeafNodes());
    std::unordered_map<const InfoNode*, unsigned int> moduleIndex;
    for (const InfoNode* leaf : tree.leafNodes())
      modules.push_back(moduleIndex.insert(std::make_pair(leaf->parent(), static_cast<unsigned int>(moduleIndex.size()))).first->second);
    return modules;
  }

  const MetaDataEncodingFlow& codedFlowOf(const PartitionTree& tree)
  {
    if (tree.metaDataEncodingFlow() == nullptr)
      throw std::logic_error("The search under --meta-data-encoding needs the coded flow of the network");
    return *tree.metaDataEncodingFlow();
  }

} // namespace

MetaDataEncodingSearch::MetaDataEncodingSearch(PartitionSearch& search)
    : m_search(search), m_tree(search.tree()), m_flow(codedFlowOf(search.tree())) {}

void MetaDataEncodingSearch::run(bool alsoFromMetaDataPartitions)
{
  const Config& config = m_search.getConfig();
  const bool startsFromGivenModules = m_tree.haveModules();
  searchTwoLevel();
  if (config.metaDataEncodingNoClassMoves || m_tree.haveHardPartition())
    return;

  const auto summary = [this]() {
    return fmt::format(FMT_STRING("codelength {}, {} modules"), text::toPrecision(m_tree.getHierarchicalCodelength()), m_tree.numTopModules());
  };

  unsigned int numMoves = 0;
  {
    Log::ScopedMute mute;
    numMoves = searchWithClassMoves();
  }
  if (numMoves > 0)
    Console().status("Class moves", fmt::format(FMT_STRING("{} {} {}"), numMoves, Console::arrow(), summary()));
  if (startsFromGivenModules || !alsoFromMetaDataPartitions)
    return;

  std::vector<unsigned int> bestModules = topModuleOfLeafNodes();
  double bestCodelength = m_tree.getHierarchicalCodelength();
  bool treeIsBest = true;
  const std::pair<const char*, const std::vector<unsigned int>*> starts[] = {
    { "From cells", &m_flow.nodeCell },
    { "From modules", &m_flow.nodePlainModule },
  };
  for (const auto& start : starts) {
    {
      Log::ScopedMute mute;
      searchFrom(*start.second, config.tuneIterationLimit);
      searchWithClassMoves();
    }
    Console().status(start.first, summary());
    treeIsBest = m_tree.getHierarchicalCodelength() < bestCodelength - config.minimumCodelengthImprovement;
    if (treeIsBest) {
      bestModules = topModuleOfLeafNodes();
      bestCodelength = m_tree.getHierarchicalCodelength();
    }
  }
  if (!treeIsBest) {
    // Back to the kept partition, through the part of the search that builds the tree from it
    Log::ScopedMute mute;
    searchFrom(bestModules, 1);
  }
}

void MetaDataEncodingSearch::searchTwoLevel()
{
  TwoLevelSearch(m_search).run();
}

void MetaDataEncodingSearch::searchFrom(const std::vector<unsigned int>& modules, unsigned int tuneIterationLimit)
{
  const ScopedTuneIterationLimit limit(m_search.getConfig(), tuneIterationLimit);
  m_search.initPartition(modules, false);
  searchTwoLevel();
}

unsigned int MetaDataEncodingSearch::searchWithClassMoves()
{
  unsigned int numMoves = 0;
  for (unsigned int moves = moveClasses(); moves > 0; moves = moveClasses()) {
    numMoves += moves;
    searchTwoLevel();
  }
  return numMoves;
}

unsigned int MetaDataEncodingSearch::moveClasses()
{
  const unsigned int numNodes = m_tree.numLeafNodes();
  const unsigned int numClasses = m_flow.numClasses;
  const unsigned int mixed = numClasses;
  const unsigned int unset = numClasses + 1;
  // Every move shortens the codelength, so the moves end. The limit bounds the time they take.
  const unsigned int maxMoves = 2 * numClasses + 2;

  unsigned int numMoves = 0;
  std::vector<unsigned int> candidate(numNodes);
  while (numMoves < maxMoves) {
    const std::vector<unsigned int> modules = topModuleOfLeafNodes();
    const unsigned int numModules = *std::max_element(modules.begin(), modules.end()) + 1;
    std::vector<unsigned int> moduleClass(numModules, unset);
    for (unsigned int i = 0; i < numNodes; ++i) {
      unsigned int& known = moduleClass[modules[i]];
      known = known == unset || known == m_flow.nodeClass[i] ? m_flow.nodeClass[i] : mixed;
    }
    std::vector<unsigned int> numPureModules(numClasses, 0);
    std::vector<unsigned int> firstPureModule(numClasses, numModules);
    for (unsigned int m = 0; m < numModules; ++m) {
      if (moduleClass[m] < numClasses && numPureModules[moduleClass[m]]++ == 0)
        firstPureModule[moduleClass[m]] = m;
    }
    std::vector<char> classInMixedModule(numClasses, 0);
    for (unsigned int i = 0; i < numNodes; ++i) {
      if (moduleClass[modules[i]] == mixed)
        classInMixedModule[m_flow.nodeClass[i]] = 1;
    }

    double bestCodelength = MetaDataEncodingMapEquation::codelength(m_flow, modules) - m_search.getConfig().minimumCodelengthImprovement;
    std::vector<unsigned int> bestModules;
    const auto price = [&]() {
      const double codelength = MetaDataEncodingMapEquation::codelength(m_flow, candidate);
      if (codelength < bestCodelength) {
        bestCodelength = codelength;
        bestModules = candidate;
      }
    };
    for (unsigned int c = 0; c < numClasses; ++c) {
      // With no module of its own the class gathers in a new one, which exists as the
      // class then stands in modules that it shares, fewer than there are nodes.
      const unsigned int target = firstPureModule[c];
      // The modules that hold only this class, as one module
      if (numPureModules[c] > 1) {
        for (unsigned int i = 0; i < numNodes; ++i)
          candidate[i] = moduleClass[modules[i]] == c ? target : modules[i];
        price();
      }
      // The whole class as one module, also the nodes that share a module with other classes
      if (classInMixedModule[c]) {
        for (unsigned int i = 0; i < numNodes; ++i)
          candidate[i] = m_flow.nodeClass[i] == c ? target : modules[i];
        price();
      }
    }
    if (bestModules.empty())
      break;

    // Merge and fine-tune from the move. The coarse-tune waits for the search that follows.
    searchFrom(bestModules, 2);
    ++numMoves;
  }
  return numMoves;
}

std::vector<unsigned int> MetaDataEncodingSearch::topModuleOfLeafNodes() const
{
  return parentOfLeafNodes(m_tree);
}

std::vector<unsigned int> searchModulesWithoutMetaData(Network& network, const Config& config, RunControl& control)
{
  Config plainConfig = config;
  plainConfig.metaDataEncoding = false;
  plainConfig.metaDataFile.clear();
  plainConfig.twoLevel = true;

  const Log::ScopedMute mute;
  PartitionSearch plain(plainConfig, control);
  plain.initNetworkWithoutMetaData(network);
  plain.run();
  return parentOfLeafNodes(plain.tree());
}

void splitSubModulesByCell(const PartitionTree& tree, std::vector<unsigned int>& subModuleOfEachLeaf)
{
  const unsigned int numCells = codedFlowOf(tree).numCells;
  std::map<std::pair<unsigned int, unsigned int>, unsigned int> partIndex;
  for (unsigned int i = 0; i < tree.numLeafNodes(); ++i) {
    // The cell that holds the node, which is the one it has a share of
    unsigned int cell = numCells;
    for (const auto& group : tree.leafNodes()[i]->layerTeleFlowData()) {
      if (group.layerId < numCells && group.teleportWeight > 0.0) {
        cell = group.layerId;
        break;
      }
    }
    const auto inserted = partIndex.insert(std::make_pair(std::make_pair(subModuleOfEachLeaf[i], cell), static_cast<unsigned int>(partIndex.size())));
    subModuleOfEachLeaf[i] = inserted.first->second;
  }
}

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING
